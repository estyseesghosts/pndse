#!/usr/bin/env python3
"""Host perf harness for P8's output-neutral engine work.

Four host-only proxies, reported before and after the work lands:

* scan bytes: exact bytes compared by the retained-layer checks over a
  200 KiB character range and an 8 KiB map, with watch stamps off and (when
  the adoption API exists) on with a watched writer.
* divide counts: `div` instructions in rec_primitive_vertex at -O2, plus a
  group-boundary sweep over all four primitives and 300 vertex counts.
* timer parity: NitroPort_SyncTimers against an exact-division reference
  across the four prescalers and V-count line arithmetic, plus a host cost
  proxy (not a console measurement).
* perfrep cost proxy: wall time of report() over 600-sample windows on the
  host (not a console measurement).

No hardware claim is made here; the ports re-rank costs on console.
"""

from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
SCRATCH = Path.home() / "scratch"


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end]


def between(source: str, begin: str, end: str) -> str:
    start = source.index(begin)
    stop = source.index(end, start)
    return source[start:stop]


def build(tmp: Path, name: str, code: str, *, compile_only: bool = False,
          includes: tuple[Path, ...] = ()) -> Path:
    src = tmp / f"{name}.c"
    exe = tmp / f"{name}.exe"
    src.write_text(code, encoding="utf-8")
    cmd = [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra"]
    cmd += [f"-I{path}" for path in includes]
    cmd += ["-o", str(exe), str(src)]
    result = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(f"compile failed: {name}")
    return exe if not compile_only else src


def run(exe: Path) -> str:
    result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(f"run failed: {exe.name}")
    return result.stdout.strip()


def scan_probe(tmp: Path) -> str:
    retained = (ROOT / "src/graphics/g2d/g2d_retained.c").read_text(encoding="utf-8")
    parts = {
        "CHARS_SAME": function(retained, "bool kj_g2d_chars_same("),
        "CHARS_KEEP": function(retained, "void kj_g2d_chars_keep("),
        "SEGMENTS": function(retained, "static bool map_segments("),
        "MAP_MATCH": function(retained, "bool kj_g2d_map_matches("),
        "MAP_KEEP": function(retained, "void kj_g2d_map_keep("),
        "BG_MATCH": function(retained, "bool kj_g2d_bg_cache_matches("),
        "BG_KEEP": function(retained, "void kj_g2d_bg_cache_keep("),
        "OBJ_MATCH": function(retained, "bool kj_g2d_obj_cache_matches("),
        "OBJ_KEEP": function(retained, "void kj_g2d_obj_cache_keep("),
    }
    has_watch = "/* P8: watch stamps */" in retained
    if has_watch:
        parts["WATCH"] = between(retained, "/* P8: watch stamps */", "/* ------------------------------------------------------- affine retention */")

    fixture = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HGSS_PROFILE_OFF
#define KJ_G2D_MAP_MAX 8192u
#define KJ_G2D_CACHE_QUADS 8192u
#define KJ_G2D_CACHE_KEY_BYTES 64u
#define KJ_G2D_EDGE_QUADS 48u
#define KJ_G2D_WATCH_UNWATCHED UINT32_MAX

typedef struct { int16_t x, y; } kj_v2d;
typedef struct {
    bool valid;
    uint8_t key[KJ_G2D_CACHE_KEY_BYTES];
    uint16_t pal[256];
    uint8_t map[KJ_G2D_MAP_MAX];
    uint32_t map_off, map_len;
    uint8_t *chars;
    uint32_t char_lo, char_len, char_cap;
    uint8_t ext[0x2000];
    const uint8_t *ext_src;
    uint8_t oam[0x400];
    int8_t oam_wide_dx[128];
    uint16_t slots[KJ_G2D_CACHE_QUADS];
    uint32_t count;
    kj_v2d *quads, *band, *edge;
} kj_g2d_layer_cache;

typedef struct {
    const uint8_t *key;
    const uint16_t *pal;
    const uint8_t *vram;
    uint32_t vram_size;
    uint32_t map_off, map_len;
    const uint8_t *ext;
} kj_g2d_bg_cache_source;

typedef struct {
    const uint8_t *key;
    const uint8_t *oam;
    const int8_t *wide_dx;
    uint32_t wide_dx_off;
    const uint16_t *pal;
    const uint8_t *ext;
    const uint8_t *vram;
} kj_g2d_obj_cache_source;

static uint64_t s_scanned;
static bool kj_bytes_same(const void *a, const void *b, size_t n) {
    s_scanned += n;
    return memcmp(a, b, n) == 0;
}
uint32_t kj_g2d_char_bytes_compared;
$PARTS

#define REPEAT 1000
#define CHAR_LEN (200u * 1024u)
#define MAP_LEN 8192u
static uint8_t s_vram[256u * 1024u];
static uint8_t s_key[KJ_G2D_CACHE_KEY_BYTES], s_ext[0x2000];

int main(void) {
    for (uint32_t i = 0; i < sizeof(s_vram); ++i) {
        s_vram[i] = (uint8_t)(i * 7u + 3u);
    }
    memset(s_key, 0x5A, sizeof(s_key));
    memset(s_ext, 0x33, sizeof(s_ext));
    kj_g2d_layer_cache lc;
    memset(&lc, 0, sizeof(lc));
    uint16_t pal[256];
    for (unsigned i = 0; i < 256; ++i) {
        pal[i] = (uint16_t)(i * 3u);
    }
    kj_g2d_bg_cache_source src = {s_key, pal, s_vram, sizeof(s_vram), 0x4000u, MAP_LEN, s_ext};
    kj_g2d_bg_cache_keep(&lc, &src, 0u, CHAR_LEN, KJ_G2D_CACHE_KEY_BYTES);
    if (!lc.valid) {
        puts("FAIL scan: cache did not publish");
        return 1;
    }
    s_scanned = 0;
    for (int i = 0; i < REPEAT; ++i) {
        if (!kj_g2d_bg_cache_matches(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
            puts("FAIL scan: unchanged range did not match");
            return 1;
        }
    }
    printf("scan off: %llu bytes over %d checks\n",
           (unsigned long long)s_scanned, REPEAT);
$WATCH_TEST
    return 0;
}
"""
    watch_test = ""
    if has_watch:
        watch_test = r"""
    kj_g2d_watch_init(s_vram, sizeof(s_vram));
    kj_g2d_watch_enable(true);
    /* Rebuild and record stamps on the watched path, then measure clean scans. */
    kj_g2d_bg_cache_keep(&lc, &src, 0u, CHAR_LEN, KJ_G2D_CACHE_KEY_BYTES);
    if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL watch: first watched check did not match");
        return 1;
    }
    const uint32_t skipped_base = kj_g2d_watch_skipped_bytes;
    s_scanned = 0;
    for (int i = 0; i < REPEAT; ++i) {
        if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
            puts("FAIL watch: clean watched range did not match");
            return 1;
        }
    }
    printf("scan stamped: %llu bytes over %d checks, %lu skipped bytes\n",
           (unsigned long long)s_scanned, REPEAT,
           (unsigned long)(kj_g2d_watch_skipped_bytes - skipped_base));
    if (s_scanned != 8768000ull ||
        (kj_g2d_watch_skipped_bytes - skipped_base) != 212992000ull) {
        puts("FAIL watch: expected exact skip of map+char bytes");
        return 1;
    }
    /* A watched write inside the char range must force the rebuild. */
    s_scanned = 0;
    s_vram[0x1000u] ^= 0x5Au;
    kj_g2d_watch_written(s_vram + 0x1000u, 16u);
    if (kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        printf("FAIL watch: watched write read clean (scanned %llu skipped %lu)\n",
               (unsigned long long)s_scanned,
               (unsigned long)(kj_g2d_watch_skipped_bytes - skipped_base));
        return 1;
    }
    printf("watch dirty: rebuild triggered after watched write, %llu bytes compared\n",
           (unsigned long long)s_scanned);
"""
    code = fixture.replace("$PARTS", "\n".join(parts.values())).replace(
        "$WATCH_TEST", watch_test
    ).replace("$WATCH", parts["WATCH"] if has_watch else "")
    exe = build(tmp, "p8_scan", code)
    return run(exe)


def divide_probe(tmp: Path) -> str:
    vertex = (ROOT / "src/runtime/kj_g3_vertex_internal.h").read_text(encoding="utf-8")
    body = function(vertex, "static void rec_primitive_vertex(void)").replace(
        "static void rec_primitive_vertex(void)", "void rec_primitive_vertex(void)", 1
    )
    code = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct { bool active; unsigned palette_need; } rec_state;
static rec_state s_rec = {true, 1u};
static unsigned s_primitive, s_prim_count;
static void *s_batch = (void *)1;
static bool s_batch_ok = true;
static unsigned s_rooms, s_closes, s_batch_closes, s_opens;
static bool rec_palette_room(void) { return s_rooms != 0u; }
__attribute__((noinline)) static void rec_close_block(void) { ++s_closes; }
__attribute__((noinline)) static void close_batch(void) { ++s_batch_closes; }
__attribute__((noinline)) static void rec_open_block(void) { ++s_opens; }
$BODY

int main(void) {
    for (unsigned p = 0; p < 4u; ++p) {
        const unsigned group = p == 0u ? 3u : p == 1u ? 4u : 0u;
        for (unsigned k = 0; k < 300u; ++k) {
            s_primitive = p;
            s_prim_count = k;
            s_rooms = 0u;
            s_closes = s_batch_closes = s_opens = 0u;
            rec_primitive_vertex();
            const unsigned want = group != 0u && k % group == 0u ? 1u : 0u;
            const unsigned got = s_closes != 0u ? 1u : 0u;
            if (want != got || (want && (s_batch_closes != 1u || s_opens != 1u))) {
                printf("FAIL group: primitive %u vertex %u want %u got %u\n", p, k, want, got);
                return 1;
            }
        }
    }
    puts("PASS group sweep: 1200 primitive/vertex cases");
    return 0;
}
""".replace("$BODY", body)
    exe = build(tmp, "p8_divide", code)
    print(run(exe))
    obj = tmp / "p8_divide.o"
    cmd = [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-c", "-o", str(obj),
           str(tmp / "p8_divide.c")]
    result = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        sys.stderr.write(result.stderr)
        raise SystemExit("compile -c failed: p8_divide")
    dis = subprocess.run(["objdump", "-d", "--disassemble=rec_primitive_vertex", str(obj)],
                         capture_output=True, text=True, check=True).stdout
    divs = len(re.findall(r"\b(?:idiv|div)[lbqw]?\b", dis))
    print(f"divide count: {divs} div instruction(s) in rec_primitive_vertex (-O2, host x86-64)")


def timer_probe(tmp: Path) -> str:
    source = (ROOT / "src/compat/nitro/src/port_timer.c").read_text(encoding="utf-8")
    lines = []
    for line in source.splitlines():
        if line.startswith("#include"):
            continue
        if line.startswith("#define REG_COUNT("):
            lines.append("#define REG_COUNT(i) s_count_regs[i]")
            continue
        if line.startswith("#define REG_CONTROL("):
            lines.append("#define REG_CONTROL(i) s_control_regs[i]")
            continue
        lines.append(line)
    body = "\n".join(lines)
    code = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
typedef volatile u16 REGType16v;

#define REG_TM0CNT_L_ADDR 0u
#define REG_TM0CNT_H_ADDR 0u
#define OS_IE_TIMER0 1u
static u16 s_count_regs[4], s_control_regs[4];
static u16 reg_OS_IE, reg_OS_IF, reg_GX_VCOUNT;

u64 NitroPortPlatform_Nanoseconds(void) { return 0ull; }
$BODY

static u64 fake_now;
static u64 clock_source(void) { return fake_now; }

/* Exact-division reference of the same counter state machine. */
static const u32 ref_prescale[4] = {1, 64, 256, 1024};
static u16 ref_count[4], ref_control[4];
static u64 ref_last[4];
static u64 ref_count_one(int i, u64 counts) {
    u32 irq = (u32)OS_IE_TIMER0 << i;
    BOOL wantsIrq = (ref_control[i] & TMCNT_IRQ) && (reg_OS_IE & irq);
    u64 used = 0;
    while (counts > 0) {
        u32 toOverflow = 0x10000u - ref_count[i];
        if (counts < toOverflow) {
            ref_count[i] += (u32)counts;
            used += counts;
            break;
        }
        if (wantsIrq && (reg_OS_IF & irq)) {
            ref_count[i] += toOverflow - 1u;
            used += toOverflow - 1u;
            break;
        }
        counts -= toOverflow;
        used += toOverflow;
        ref_count[i] = sTimers[i].reload;
        if (ref_control[i] & TMCNT_IRQ) {
            reg_OS_IF |= irq;
        }
        if (i < 3 && (ref_control[i + 1] & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                         (TMCNT_ENABLE | TMCNT_CASCADE)) {
            (void)ref_count_one(i + 1, 1);
        }
        if (!wantsIrq && counts > 0) {
            u64 period = 0x10000u - sTimers[i].reload;
            u64 whole = counts / period;
            if (whole > 0 && i < 3 &&
                (ref_control[i + 1] & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                    (TMCNT_ENABLE | TMCNT_CASCADE)) {
                (void)ref_count_one(i + 1, whole);
            }
            counts -= whole * period;
            used += whole * period;
        }
    }
    return used;
}

static int mismatch;

int main(void) {
    const u64 deltas[] = {0ull, 1ull, 63ull, 64ull, 65ull, 255ull, 256ull, 257ull,
                          1023ull, 1024ull, 1025ull, 100000ull, 558566ull,
                          20000000ull, 1000000000ull, 0x1FFFFFFFFull};
    const unsigned n = sizeof(deltas) / sizeof(deltas[0]);
    NitroPort_SetClockSource(clock_source);
    NitroPort_VBlankStarts();
    for (unsigned p = 0; p < 4u; ++p) {
        for (unsigned d = 0; d < n; ++d) {
            fake_now = 0ull;
            NitroPort_SetClockSource(clock_source);
            NitroPort_TimerSetReload(0, 0x1234u);
            NitroPort_TimerSetControl(0, (u16)(TMCNT_ENABLE | p));
            const u64 delta = deltas[d];
            fake_now = delta;
            /* Set up both state machines at the same starting point. */
            for (int i = 0; i < 4; ++i) {
                sTimers[i].last = 0ull;
                sTimers[i].counter = sTimers[i].reload;
                ref_control[i] = sTimers[i].control;
                ref_count[i] = sTimers[i].counter;
                ref_last[i] = 0ull;
            }
            reg_OS_IE = 0u;
            reg_OS_IF = 0u;
            NitroPort_SyncTimers();
            for (int i = 0; i < 4; ++i) {
                if (!(sTimers[i].control & TMCNT_ENABLE) ||
                    (sTimers[i].control & TMCNT_CASCADE) || delta == 0ull) {
                    continue;
                }
                const u64 counts = delta / ref_prescale[p];
                (void)ref_count_one(i, counts);
                ref_last[i] = delta;
            }
            /* Direct check on timer 0's counter and the V-count line. */
            if (sTimers[0].counter != ref_count[0] ||
                reg_GX_VCOUNT != (u16)((192u + (delta / CYCLES_PER_LINE) % LINES_PER_FRAME) % LINES_PER_FRAME)) {
                printf("FAIL timer: prescaler %u delta %llu counter %u vs %u vcount %u\n",
                       p, (unsigned long long)delta, sTimers[0].counter, ref_count[0],
                       reg_GX_VCOUNT);
                ++mismatch;
            }
        }
    }
    /* Host cost proxy: 200k syncs across prescalers, no console claim. */
    struct timespec t0, t1;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
    fake_now = 558566ull;
    for (unsigned i = 0; i < 200000u; ++i) {
        fake_now += 558566ull;
        sTimers[0].last = fake_now - 558566ull;
        NitroPort_SyncTimers();
    }
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
    const double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 +
                      (double)(t1.tv_nsec - t0.tv_nsec);
    printf("timer parity: %u prescaler/delta cases, %d mismatches; "
           "200k sync host proxy %.1f ns/sync\n", 4u * n, mismatch, ns / 200000.0);
    return mismatch != 0;
}
"""
    code = code.replace("$BODY", body)
    exe = build(tmp, "p8_timer", code, compile_only=False)
    return run(exe)


def perfrep_probe(tmp: Path) -> str:
    inc = tmp / "inc"
    inc.mkdir(exist_ok=True)
    (inc / "3ds.h").write_text(
        "#ifndef P8_STUB_3DS_H\n#define P8_STUB_3DS_H\n"
        "#define SYSCLOCK_ARM11 268000000u\n"
        "typedef uint32_t u32;\ntypedef uint64_t u64;\n"
        "#define R_FAILED(r) ((r) != 0)\n#endif\n", encoding="utf-8")
    (inc / "citro3d.h").write_text("#ifndef P8_STUB_CITRO3D_H\n#define P8_STUB_CITRO3D_H\n#endif\n", encoding="utf-8")
    (inc / "audio").mkdir(exist_ok=True)
    (inc / "audio" / "audio.h").write_text(
        "#ifndef P8_STUB_AUDIO_H\n#define P8_STUB_AUDIO_H\n"
        "#include <stdint.h>\nvoid kj_audio_pmu_totals(uint64_t *, uint64_t *, uint64_t *);\n#endif\n",
        encoding="utf-8")
    (inc / "diagnostics").mkdir(exist_ok=True)
    (inc / "diagnostics" / "log.h").write_text(
        "#ifndef P8_STUB_LOG_H\n#define P8_STUB_LOG_H\n"
        "void kj_log(const char *fmt, ...);\n#endif\n", encoding="utf-8")
    code = r"""
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include "diagnostics/perf.h"

static uint64_t s_tick;
static uint32_t s_refresh;
uint64_t svcGetSystemTick(void) { return s_tick; }
uint32_t C3D_FrameCounter(int n) { (void)n; return s_refresh; }
void kj_log(const char *fmt, ...) { (void)fmt; }
void kj_audio_pmu_totals(uint64_t *c, uint64_t *i, uint64_t *d) {
    *c = *i = *d = 0ull;
}
#include "diagnostics/perf.c"

int main(void) {
    /* Fill one 600-sample window with varied stage values. */
    for (unsigned i = 0; i < WINDOW; ++i) {
        s_tick += 1000u;
        s_refresh += 2u;
        kj_perf_publish_begin(i);
        kj_perf_add(KJ_PERF_LOGIC, 500u + (i % 37u) * 13u);
        kj_perf_add(KJ_PERF_G2D, 120u + (i % 11u) * 7u);
        kj_perf_add(KJ_PERF_G3D, 80u + (i % 17u) * 5u);
        s_tick += 800u;
        kj_perf_publish_end(i);
    }
    const unsigned REPEAT = 200u;
    const unsigned TRIALS = 5u;
    double samples[TRIALS];
    for (unsigned t = 0; t < TRIALS; ++t) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
        for (unsigned i = 0; i < REPEAT; ++i) {
            report();
        }
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
        samples[t] = ((double)(t1.tv_sec - t0.tv_sec) * 1e9 +
                      (double)(t1.tv_nsec - t0.tv_nsec)) / 1000.0 / (double)REPEAT;
    }
    for (unsigned i = 1; i < TRIALS; ++i) {
        const double key = samples[i];
        unsigned j = i;
        while (j > 0u && samples[j - 1u] > key) {
            samples[j] = samples[j - 1u];
            --j;
        }
        samples[j] = key;
    }
    printf("perfrep host proxy: %.1f us per 600-sample report (median of %u trials, cpu time)\n",
           samples[TRIALS / 2u], TRIALS);
    return 0;
}
"""
    exe = build(tmp, "p8_perfrep", code, includes=(inc, ROOT / "src"))
    return run(exe)


def main() -> int:
    SCRATCH.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix="p8-harness-", dir=str(SCRATCH)))
    try:
        print(scan_probe(tmp))
        divide_probe(tmp)
        print(timer_probe(tmp))
        print(perfrep_probe(tmp))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
