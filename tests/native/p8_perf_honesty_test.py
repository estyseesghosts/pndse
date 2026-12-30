#!/usr/bin/env python3
"""A3#12 regression for P8's measurement-honesty instruments in perf.c.

Compiles the real perf.c against host stubs and pins:

* deadlines on the physical refresh counter (not emulated V-blanks);
* an explicit lost-tick counter for physical refreshes with no game tick;
* empty submissions that neither clear a deadline nor count as presented;
* exact percentile selection (select_rank) against a sorted reference;
* the self-contained fs-stats API, stall reporting and perf stages.
"""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"

CODE = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "diagnostics/perf.h"

static uint64_t s_tick;
static uint32_t s_refresh;
static char s_log[16384];
static unsigned s_log_len;

uint64_t svcGetSystemTick(void) { return s_tick; }
uint32_t C3D_FrameCounter(int n) { (void)n; return s_refresh; }
void kj_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (s_log_len < sizeof(s_log)) {
        int n = vsnprintf(s_log + s_log_len, sizeof(s_log) - s_log_len, fmt, ap);
        if (n > 0) {
            s_log_len += (unsigned)n;
        }
    }
    va_end(ap);
}
void kj_audio_pmu_totals(uint64_t *c, uint64_t *i, uint64_t *d) {
    *c = *i = *d = 0ull;
}
#include "diagnostics/perf.c"

int main(void) {
    /* Physical-refresh deadline: 5 physical refreshes, only 2 emulated
     * V-blanks -> a miss that the old emulated clock could not see. */
    s_tick = 100u;
    s_refresh = 0u;
    kj_perf_vblank_begin();
    kj_perf_vblank_end();
    kj_perf_publish_begin(1u);
    s_tick += 100u;
    s_refresh += 2u;
    kj_perf_publish_end(1u);
    assert(s_misses == 0u);
    s_tick += 100u;
    kj_perf_vblank_end(); /* emulated interval 2 */
    s_tick += 100u;
    kj_perf_vblank_end(); /* emulated interval 4, physical still 2 */
    s_refresh += 5u;      /* five physical refreshes elapsed while blocked */
    kj_perf_publish_begin(2u);
    s_tick += 100u;
    kj_perf_publish_end(2u);
    assert(s_misses == 1u);
    puts("PASS physical deadline: miss counted on refresh counter");

    /* The converse: 2 physical refreshes, 5 emulated V-blanks -> no miss. */
    s_misses = 0u;
    s_vblanks_since_publish = 0u;
    kj_perf_vblank_end();
    kj_perf_vblank_end();
    kj_perf_vblank_end();
    kj_perf_vblank_end();
    s_refresh += 2u;
    kj_perf_publish_begin(3u);
    s_tick += 100u;
    kj_perf_publish_end(3u);
    assert(s_misses == 0u);
    puts("PASS physical deadline: catch-up ticks are not a miss");

    /* Lost game ticks: a physical refresh gap between vblank_begin calls
     * with no game tick is counted explicitly. */
    s_have_vblank_refresh = false;
    s_lost_ticks = 0u;
    s_lost_total = 0u;
    s_refresh += 1u;
    kj_perf_vblank_begin();
    s_refresh += 4u; /* 3 refreshes passed with no tick */
    kj_perf_vblank_begin();
    s_refresh += 1u;
    kj_perf_vblank_begin();
    assert(s_lost_ticks == 3u && s_lost_total == 3u);
    puts("PASS lost ticks: 3 uncounted refreshes");

    /* Empty submission: does not clear the deadline or count as presented. */
    s_misses = 0u;
    s_empty_presents = 0u;
    s_any_publish = true;
    s_vblanks_since_publish = 5u;
    const uint32_t last_real = s_last_real;
    const uint64_t last_submit = s_last_submit;
    kj_perf_publish_begin(4u);
    s_tick += 100u;
    s_refresh += 7u;
    kj_perf_publish_empty(4u);
    assert(s_misses == 0u && s_empty_presents == 1u);
    assert(s_last_real == last_real && s_last_submit == last_submit);
    assert(s_vblanks_since_publish == 5u);
    assert(s_real_interval[s_n == 0u ? WINDOW - 1u : s_n - 1u] == 0xFFFFFFFFu);
    kj_perf_publish_begin(5u);
    s_tick += 100u;
    kj_perf_publish_end(5u);
    assert(s_misses == 1u);
    puts("PASS empty submission: deadline survives to the next real picture");

    /* Exact percentile selection against a sorted reference. */
    uint32_t a[257], b[257];
    uint32_t state = 0x12345678u;
    for (unsigned i = 0u; i < 257u; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        a[i] = b[i] = state % 10000u;
    }
    qsort(b, 257u, sizeof(b[0]), cmp_u32);
    for (unsigned r = 0u; r < 257u; ++r) {
        assert(select_rank(a, 257, (int)r) == b[r]);
    }
    puts("PASS select_rank: exact ranks on 257 values");

    /* Self-contained fs-stats API and stall reporting. */
    NitroPort_FsStatsReset();
    NitroPort_FsRecordRead(4096u, 12000000ull, true, 8192u);
    NitroPort_FsRecordRead(2048u, 3000000ull, false, 0ull);
    NitroPort_SetHostRead(true);
    assert(NitroPort_InHostRead() && NitroPort_TakeHostRead());
    assert(!NitroPort_TakeHostRead());
    NitroPortFsStats fs;
    NitroPort_FsStatsSnapshot(&fs);
    assert(fs.reads == 2u && fs.bytes == 6144u && fs.host_nanos == 15000000ull);
    assert(fs.cache_misses == 1u && fs.readahead_bytes == 8192u &&
           fs.max_read_nanos == 12000000ull);
    s_log_len = 0u;
    NitroPort_SetHostRead(true);
    (void)NitroPort_TakeHostRead();
    NitroPort_SetHostRead(true);
    kj_perf_add(KJ_PERF_LOGIC, STALL_REPORT_TICKS + 1u);
    assert(strstr(s_log, "[stall] logic") != NULL &&
           strstr(s_log, "in host read") != NULL);
    /* A read in an earlier, short sample is not this stall's. */
    s_log_len = 0u;
    memset(s_log, 0, sizeof(s_log));
    NitroPort_SetHostRead(true);
    NitroPort_SetHostRead(false);
    NitroPort_FsRecordRead(16u, 9000000ull, true, 0u);
    kj_perf_add(KJ_PERF_LOGIC, 1u);
    kj_perf_add(KJ_PERF_LOGIC, STALL_REPORT_TICKS + 1u);
    assert(strstr(s_log, "[stall] logic") != NULL && strstr(s_log, "in host read") == NULL &&
           strstr(s_log, "(0 us in pack reads)") != NULL);
    s_log_len = 0u;
    memset(s_log, 0, sizeof(s_log));
    NitroPort_FsRecordRead(16u, 9000000ull, true, 0u);
    kj_perf_add(KJ_PERF_LOGIC, STALL_REPORT_TICKS + 1u);
    assert(strstr(s_log, "(9000 us in pack reads)") != NULL);
    NitroPort_FsStatsReset();
    NitroPort_FsStatsSnapshot(&fs);
    assert(fs.reads == 0u && fs.bytes == 0u);
    assert(KJ_PERF_STAGE_COUNT == 16);
    /* The swap-wait report stage exists by name: a display wait inside the
     * publish must not be read as prepare work. Its name is what the [perf]
     * line prints, so a rename or removal is caught here. */
    assert(strcmp(s_stage_names[KJ_PERF_PUB_SWAP], "pub_swap") == 0);
    assert(strcmp(s_stage_names[KJ_PERF_PUB_PREPARE], "pub_prep") == 0);
    puts("PASS fs-stats API, stall reporting and perf stages");
    return 0;
}
"""


def main() -> int:
    inc = None
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-honesty-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        inc = tmp / "inc"
        inc.mkdir(exist_ok=True)
        (inc / "3ds.h").write_text(
            "#ifndef P8_3DS_H\n#define P8_3DS_H\n#define SYSCLOCK_ARM11 268000000u\n"
            "typedef uint32_t u32;\ntypedef uint64_t u64;\n#define R_FAILED(r) ((r) != 0)\n#endif\n",
            encoding="utf-8")
        (inc / "citro3d.h").write_text("#ifndef P8_C3D_H\n#define P8_C3D_H\n#endif\n", encoding="utf-8")
        (inc / "audio").mkdir(exist_ok=True)
        (inc / "audio" / "audio.h").write_text(
            "#ifndef P8_AUDIO_H\n#define P8_AUDIO_H\n#include <stdint.h>\n"
            "void kj_audio_pmu_totals(uint64_t *, uint64_t *, uint64_t *);\n#endif\n",
            encoding="utf-8")
        (inc / "diagnostics").mkdir(exist_ok=True)
        (inc / "diagnostics" / "log.h").write_text(
            "#ifndef P8_LOG_H\n#define P8_LOG_H\nvoid kj_log(const char *fmt, ...);\n#endif\n",
            encoding="utf-8")
        src = tmp / "honesty.c"
        exe = tmp / "honesty.exe"
        src.write_text(CODE, encoding="utf-8")
        result = subprocess.run([CC, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                                 f"-I{inc}", f"-I{ROOT / 'src'}", "-o", str(exe), str(src)],
                                capture_output=True, text=True, check=False)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return 1
        result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(result.stdout)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
