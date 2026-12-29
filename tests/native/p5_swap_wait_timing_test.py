#!/usr/bin/env python3
"""Host regression test for the publish swap-wait timing split (AB39).

Compiles the real renderer_wait_shown() and kj_ctr_publish_frame() bodies
from src/graphics/renderer.c against stubs that advance a deterministic tick
inside each stage. Pins:

* the bounded swap wait is reported as its own stage (PUB_SWAP), never inside
  PUB_PREPARE, which times renderer_prepare_frame alone;
* the publish total still covers every tick of the publish (parent total
  unchanged: the sum of the sub-stages still equals begin-to-end elapsed time);
* pacing and skip behavior are untouched: the bounded swap wait decides the
  skip exactly as before, the dry-slot skip and the pending-swap skip never
  run two in a row, and a skipped picture records no stage (present_skipped
  clears the slot) and pays no prepare probe;
* a release build (HGSS_PROFILE_OFF) contains no tick probe or stage add at
  all, enforced at compile time by poisoning kj_perf_now and kj_perf_add.

A second case compiles the real perf.c and pins the reporting side: the pub_swap
stage is named and counted, every stage gets one [perf] line in a 600-sample
window report, and the longest such line fits the log ring's line buffer.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
RENDERER = ROOT / "src/graphics/renderer.c"
PERF = ROOT / "src/diagnostics/perf.c"


def function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL swap timing: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit("FAIL swap timing: unterminated function")


HARNESS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime/kj_bridge.h"
#include "runtime/kj_capture_rules.h"
#include "runtime/kj_port.h"

/* The publish path only reads the cadence switch; keep a mutable instance so
 * the 30 Hz cadence check can turn it on. */
static kj_port_desc s_port;
#define kj_port s_port

#include "diagnostics/perf.h"
#ifdef HGSS_PROFILE_OFF
/* perf.h turns these into no-ops in a release build, which would silently
 * swallow a probe a missing guard left behind. Poison them instead: any
 * surviving call is a compile error. */
#undef kj_perf_now
#undef kj_perf_add
#define kj_perf_now() KJ_PERF_PROBE_MUST_NOT_SURVIVE_A_RELEASE_BUILD
#define kj_perf_add(stage, ticks) KJ_PERF_STAGE_ADD_MUST_NOT_SURVIVE_A_RELEASE_BUILD
#endif

typedef enum { GSPGPU_EVENT_VBlank0, GSPGPU_EVENT_VBlank1 } GSPGPU_Event;

/* Deterministic tick: only the stubs advance it, each advance charged to the
 * stage whose body performs it. */
static uint64_t s_tick;
static bool s_pending[2];
static unsigned s_clear_at[2];
static unsigned s_wait_calls[2];
static unsigned s_prepare_calls, s_draw_calls, s_record_calls;
static unsigned s_frame_begin_calls, s_frame_end_calls;
static unsigned s_begin_calls, s_end_calls, s_skipped_calls;

static uint32_t s_frames;
#ifndef HGSS_PROFILE_OFF
/* Both present counters are profiler-only in renderer.c. */
static uint32_t s_skipped_presents;
static uint32_t s_held_presents;
#endif
static float s_cmdbuf_max;
static bool s_queue_pending;
static bool s_ready;
static bool s_skipped_last;
static bool s_skip_capture;
static kj_picture_cadence s_picture_cadence;
static bool s_cadence_due;

#ifndef HGSS_PROFILE_OFF
static uint64_t s_measured[KJ_PERF_STAGE_COUNT];
static uint64_t s_publish_begin_tick, s_publish_end_tick;

uint64_t kj_perf_now(void) {
    return s_tick;
}
void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks) {
    s_measured[stage] += ticks;
}
void kj_perf_publish_begin(uint32_t scene_serial) {
    (void)scene_serial;
    ++s_begin_calls;
    s_publish_begin_tick = s_tick;
}
void kj_perf_publish_end(uint32_t game_frame) {
    (void)game_frame;
    ++s_end_calls;
    s_publish_end_tick = s_tick;
}
void kj_perf_publish_empty(uint32_t game_frame) {
    (void)game_frame;
    s_publish_end_tick = s_tick;
}
void kj_perf_present_skipped(uint32_t game_frame) {
    (void)game_frame;
    ++s_skipped_calls;
    /* The real present_skipped clears the frame stages: a skipped picture
     * takes no window slot, so its accumulated stages are dropped. */
    memset(s_measured, 0, sizeof(s_measured));
}
#endif

bool gspIsPresentPending(unsigned screen) {
    return s_pending[screen];
}
void gspWaitForEvent(GSPGPU_Event event, bool next_event) {
    (void)next_event;
    ++s_wait_calls[event];
    s_tick += 1000u; /* one held V-blank wait */
    if (s_clear_at[event] != 0u && s_clear_at[event] != 0xFFFFFFFFu &&
        s_wait_calls[event] >= s_clear_at[event]) {
        s_pending[event] = false;
    }
}

void C3D_FrameBegin(unsigned flags) {
    (void)flags;
    ++s_frame_begin_calls;
    s_tick += 3u; /* GPU wait */
}
void C3D_FrameEnd(unsigned flags) {
    (void)flags;
    ++s_frame_end_calls;
    s_tick += 5u; /* submit */
}
float C3D_GetCmdBufUsage(void) {
    return 0.25f;
}

/* Frame-local values derived once per present (renderer.c). */
typedef struct present_frame {
    const kj_frame_input *in;
    uint32_t game_frame;
    uint32_t scene_serial;
    int top_engine;
} present_frame;

static void renderer_complete_previous_queue(void) {
}
static void renderer_prepare_frame(const present_frame *f) {
    (void)f;
    ++s_prepare_calls;
    s_tick += 7u; /* measured prepare work */
}
static void renderer_draw_screens(const present_frame *f) {
    (void)f;
    ++s_draw_calls;
    s_tick += 11u; /* measured draw work */
}
static void renderer_record_submission(const present_frame *f) {
    (void)f;
    ++s_record_calls;
    s_tick += 1u; /* measured record work */
    s_queue_pending = true;
}
static void renderer_report_window(const present_frame *f) {
    (void)f;
}
static void renderer_run_test_directives(const present_frame *f) {
    (void)f;
}

__WAIT_SHOWN__
__PUBLISH__
"""


MAIN = r"""
static void reset(void) {
    memset(s_pending, 0, sizeof(s_pending));
    memset(s_clear_at, 0, sizeof(s_clear_at));
    memset(s_wait_calls, 0, sizeof(s_wait_calls));
    s_prepare_calls = s_draw_calls = s_record_calls = 0u;
    s_frame_begin_calls = s_frame_end_calls = 0u;
    s_begin_calls = s_end_calls = s_skipped_calls = 0u;
    s_tick = 0u;
    s_frames = 0u;
#ifndef HGSS_PROFILE_OFF
    s_skipped_presents = 0u;
    s_held_presents = 0u;
#endif
    s_cmdbuf_max = 0.0f;
    s_queue_pending = false;
    s_ready = true;
    s_skipped_last = false;
    s_skip_capture = false;
    memset(&s_port, 0, sizeof(s_port));
    kj_picture_cadence_init(&s_picture_cadence);
    s_cadence_due = false;
#ifndef HGSS_PROFILE_OFF
    memset(s_measured, 0, sizeof(s_measured));
    s_publish_begin_tick = s_publish_end_tick = 0u;
#endif
}

static kj_frame_input make_input(uint32_t game_frame, uint32_t vblank) {
    kj_frame_input in;
    memset(&in, 0, sizeof(in));
    in.game_frame = game_frame;
    in.vblank_count = vblank;
    return in;
}

static void fail(const char *what) {
    fprintf(stderr, "FAIL swap timing: %s\n", what);
    exit(EXIT_FAILURE);
}

int main(void) {
    kj_frame_input in;

    /* 1. Steady publish, nothing pending. Every tick advance lands in its own
     * stage; the swap wait and prepare stay disjoint. */
    reset();
    in = make_input(1u, 1u);
    kj_ctr_publish_frame(&in);
#ifndef HGSS_PROFILE_OFF
    if (s_measured[KJ_PERF_PUB_PREPARE] != 7u) {
        fail("prepare stage included work outside renderer_prepare_frame");
    }
    if (s_measured[KJ_PERF_PUB_SWAP] != 0u) {
        fail("swap wait counted without a pending swap");
    }
    if (s_measured[KJ_PERF_GPU_WAIT] != 3u || s_measured[KJ_PERF_PUB_DRAW] != 11u ||
        s_measured[KJ_PERF_PUB_RECORD] != 1u || s_measured[KJ_PERF_SUBMIT] != 5u) {
        fail("stage boundaries moved");
    }
    {
        const uint64_t stages = s_measured[KJ_PERF_GPU_WAIT] + s_measured[KJ_PERF_PUB_SWAP] +
                                s_measured[KJ_PERF_PUB_PREPARE] + s_measured[KJ_PERF_PUB_DRAW] +
                                s_measured[KJ_PERF_PUB_RECORD] + s_measured[KJ_PERF_SUBMIT];
        if (stages != s_publish_end_tick - s_publish_begin_tick) {
            fail("publish total no longer equals the sum of its sub-stages");
        }
    }
#endif
    if (s_prepare_calls != 1u || s_draw_calls != 1u || s_record_calls != 1u) {
        fail("publish skipped or duplicated a stage");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_begin_calls != 1u || s_end_calls != 1u) {
        fail("one publish must close exactly one perf publish window");
    }
#endif
    if (s_frame_begin_calls != 1u || s_frame_end_calls != 1u) {
        fail("one publish must begin and end exactly one frame");
    }

    /* 2. The previous swap is still pending: the bounded wait runs before
     * prepare, is reported as PUB_SWAP alone, and the picture is drawn once
     * the swap clears within the bound. */
    reset();
    s_pending[0] = true;
    s_clear_at[0] = 2u;
    in = make_input(2u, 2u);
    kj_ctr_publish_frame(&in);
#ifndef HGSS_PROFILE_OFF
    if (s_measured[KJ_PERF_PUB_SWAP] != 2000u) {
        fail("swap wait not reported separately from prepare");
    }
    if (s_measured[KJ_PERF_PUB_PREPARE] != 7u) {
        fail("swap wait leaked into the prepare stage");
    }
    if (s_measured[KJ_PERF_GPU_WAIT] != 3u || s_measured[KJ_PERF_PUB_DRAW] != 11u ||
        s_measured[KJ_PERF_PUB_RECORD] != 1u || s_measured[KJ_PERF_SUBMIT] != 5u) {
        fail("swap wait shifted another stage boundary");
    }
    if (s_measured[KJ_PERF_PUB_SWAP] + s_measured[KJ_PERF_PUB_PREPARE] != 2007u) {
        fail("prepare and swap wait no longer tile their old combined span");
    }
#endif
    if (s_prepare_calls != 1u || s_draw_calls != 1u) {
        fail("a clearable swap still skipped the picture");
    }
    if (s_wait_calls[0] != 2u || s_wait_calls[1] != 0u) {
        fail("the bounded swap wait did not run the two V-blank waits");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_held_presents != 2u) {
        fail("held present count lost the bounded swap waits");
    }
#endif
    if (s_skipped_last) {
        fail("a cleared swap wait must not skip the picture");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_skipped_presents != 0u) {
        fail("a cleared swap wait counted a skipped present");
    }
#endif

    /* 3. One screen stays pending past the three-wait bound: skip the
     * picture, keep the tick, and record no stage for the skipped slot. */
    reset();
    s_pending[0] = true;
    s_clear_at[0] = 0xFFFFFFFFu;
    in = make_input(3u, 3u);
    kj_ctr_publish_frame(&in);
    if (!s_skipped_last) {
        fail("pending swap past the bound did not skip the picture");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_skipped_presents != 1u) {
        fail("pending-swap skip was not counted as a skipped present");
    }
#endif
    if (s_prepare_calls != 0u || s_draw_calls != 0u || s_record_calls != 0u) {
        fail("pending swap past the bound still built the picture");
    }
    if (s_wait_calls[0] != 3u) {
        fail("bounded wait did not stop at three V-blanks");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_measured[KJ_PERF_PUB_PREPARE] != 0u || s_measured[KJ_PERF_PUB_SWAP] != 0u ||
        s_measured[KJ_PERF_PUB_DRAW] != 0u) {
        fail("skipped picture recorded a stage");
    }
#endif
#ifndef HGSS_PROFILE_OFF
    if (s_skipped_calls != 1u) {
        fail("skipped picture did not report itself to the profiler");
    }
#endif
#ifndef HGSS_PROFILE_OFF
    if (s_held_presents != 3u) {
        fail("skipped picture lost its held V-blank waits");
    }
#endif
    if (s_frame_begin_calls != 1u || s_frame_end_calls != 1u) {
        fail("skipped picture did not close its C3D frame");
    }

    /* 4. The dry-slot skip (decided before game work) returns before any
     * stage probe and without opening a frame. */
    reset();
    s_skip_capture = true;
    in = make_input(4u, 4u);
    kj_ctr_publish_frame(&in);
    if (!s_skipped_last) {
        fail("dry-slot skip did not keep the tick");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_skipped_presents != 1u) {
        fail("dry-slot skip was not counted as a skipped present");
    }
#endif
#ifndef HGSS_PROFILE_OFF
    if (s_measured[KJ_PERF_PUB_SWAP] != 0u || s_measured[KJ_PERF_PUB_PREPARE] != 0u ||
        s_measured[KJ_PERF_GPU_WAIT] != 0u) {
        fail("dry-slot skip paid a timing probe");
    }
#endif
    if (s_frame_begin_calls != 0u || s_wait_calls[0] != 0u || s_wait_calls[1] != 0u) {
        fail("dry-slot skip opened a frame or waited on a swap");
    }
#ifndef HGSS_PROFILE_OFF
    if (s_held_presents != 0u) {
        fail("dry-slot skip counted a held present");
    }
#endif

    /* 5. Skip at most one picture in a row: the publish after a skip draws. */
    reset();
    s_skip_capture = true;
    in = make_input(5u, 5u);
    kj_ctr_publish_frame(&in);
    s_skip_capture = false;
    in = make_input(6u, 6u);
    kj_ctr_publish_frame(&in);
    if (s_skipped_last || s_prepare_calls != 1u || s_draw_calls != 1u) {
        fail("the publish after a skip did not draw the picture");
    }

    /* 6. Pacing is unchanged: one-VBlank publishes with the 30 Hz option on
     * still show alternate pictures and never skip two in a row. */
    {
        unsigned shown = 0u, skipped = 0u, run_skips = 0u, worst_run = 0u;

        reset();
        s_port.thirty_hz_pictures = true;
        for (uint32_t v = 1u; v <= 40u; ++v) {
            /* The DS side commits the dry-slot decision after this publish. */
            s_skip_capture =
                kj_capture_skip_picture_cadence(false, 0u, s_skipped_last, false, 1u, s_cadence_due);
            in = make_input(v, v);
            kj_ctr_publish_frame(&in);
            if (s_skipped_last) {
                ++skipped;
                ++run_skips;
                if (run_skips > worst_run) {
                    worst_run = run_skips;
                }
            } else {
                ++shown;
                run_skips = 0u;
            }
        }
        if (worst_run > 1u || skipped == 0u || shown == 0u) {
            fail("30 Hz picture cadence skipped two pictures in a row or stopped skipping");
        }
    }

#ifdef HGSS_PROFILE_OFF
    /* A release publish still decides its skip and still counts the held
     * V-blank waits: those are [pace] counters, not timing probes. */
    reset();
    s_pending[0] = true;
    s_clear_at[0] = 2u;
    in = make_input(7u, 7u);
    kj_ctr_publish_frame(&in);
    if (s_wait_calls[0] != 2u || s_skipped_last || s_prepare_calls != 1u) {
        fail("release publish changed its swap decision or wait count");
    }
#endif

    puts("PASS swap-wait timing: swap wait separate from prepare, publish total kept, "
         "skip and pacing behavior kept");
    return EXIT_SUCCESS;
}
"""


def build_and_run_renderer(tmp: Path, cc: str, profile_off: bool) -> None:
    text = RENDERER.read_text(encoding="utf-8")
    harness = HARNESS
    harness = harness.replace("__WAIT_SHOWN__", function(text, "static bool renderer_wait_shown(void)"))
    harness = harness.replace("__PUBLISH__", function(text, "void kj_ctr_publish_frame("))
    harness += MAIN
    src = tmp / ("renderer_off.c" if profile_off else "renderer.c")
    exe = tmp / ("renderer_off.exe" if profile_off else "renderer.exe")
    src.write_text(harness, encoding="utf-8")
    args = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
            "-I", str(ROOT / "src"), "-I", str(tmp)]
    if profile_off:
        args += ["-DHGSS_PROFILE_OFF"]
    args += [str(src), str(ROOT / "src/runtime/kj_capture_rules.c"), "-o", str(exe)]
    subprocess.run(args, check=True)
    subprocess.run([str(exe)], check=True)
    if profile_off:
        print("PASS swap-wait timing: release build compiles with probes poisoned")


REPORT_CODE = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "diagnostics/perf.h"

static uint64_t s_tick;
static uint32_t s_refresh;
static char s_log[65536];
static size_t s_log_len;
static unsigned s_stage_lines;
static unsigned s_swap_lines;
static size_t s_longest_line;

uint64_t svcGetSystemTick(void) { return s_tick; }
uint32_t C3D_FrameCounter(int n) { (void)n; return s_refresh; }
void kj_audio_pmu_totals(uint64_t *c, uint64_t *i, uint64_t *d) {
    *c = *i = *d = 0ull;
}
void kj_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1u;
    if (strncmp(line, "[perf] ", 7u) == 0 && strstr(line, " us p50 ") != NULL) {
        ++s_stage_lines;
        if (strncmp(line + 7u, "pub_swap", 8u) == 0) {
            ++s_swap_lines;
        }
        if (len > s_longest_line) {
            s_longest_line = len;
        }
    }
    if (s_log_len + len + 2u < sizeof(s_log)) {
        memcpy(s_log + s_log_len, line, len);
        s_log_len += len;
        s_log[s_log_len++] = '\n';
        s_log[s_log_len] = '\0';
    }
}
#include "diagnostics/perf.c"

/* The log ring truncates at LINE_MAX_BYTES (diagnostics/log.c): a report line
 * longer than that loses its tail. */
#define LOG_LINE_MAX_BYTES 512u

/* CAPTURE and VB_UPDATE are reported only from sampled slots; this fixture
 * never calls kj_perf_capture_sampled, so those two print nothing. */
#define UNLOGGED_STAGES 2u

int main(void) {
    assert(KJ_PERF_STAGE_COUNT == 16);
    assert(strcmp(s_stage_names[KJ_PERF_PUB_SWAP], "pub_swap") == 0);
    assert(strcmp(s_stage_names[KJ_PERF_PUB_PREPARE], "pub_prep") == 0);

    /* One full window: every stage gets a value, pub_swap included. */
    for (unsigned i = 0u; i < WINDOW; ++i) {
        s_tick += 1000u;
        s_refresh += 2u;
        kj_perf_publish_begin(i);
        kj_perf_add(KJ_PERF_LOGIC, 500u + (i % 37u) * 13u);
        kj_perf_add(KJ_PERF_PUB_SWAP, (i % 7u) * 400000u);
        kj_perf_add(KJ_PERF_PUB_PREPARE, 7u + (i % 5u));
        s_tick += 800u;
        kj_perf_publish_end(i);
    }
    assert(s_stage_lines == KJ_PERF_STAGE_COUNT - UNLOGGED_STAGES);
    assert(s_swap_lines == 1u);
    assert(s_longest_line < LOG_LINE_MAX_BYTES);
    assert(strstr(s_log, "[perf] pub_swap us p50") != NULL);

    /* The worst case for the widest line: every stage at its maximum. */
    s_stage_lines = 0u;
    s_swap_lines = 0u;
    s_longest_line = 0u;
    for (unsigned i = 0u; i < WINDOW; ++i) {
        s_tick += 1000u;
        s_refresh += 2u;
        kj_perf_publish_begin(i);
        for (int s = 0; s < KJ_PERF_STAGE_COUNT; ++s) {
            kj_perf_add((enum kj_perf_stage)s, 0xFFFFFFFFu);
        }
        s_tick += 800u;
        kj_perf_publish_end(i);
    }
    assert(s_stage_lines == KJ_PERF_STAGE_COUNT - UNLOGGED_STAGES);
    assert(s_longest_line < LOG_LINE_MAX_BYTES);

    puts("PASS swap-wait timing: pub_swap named and reported within the log line limit");
    return 0;
}
"""


def build_and_run_report(tmp: Path, cc: str) -> None:
    inc = tmp / "inc"
    (inc / "audio").mkdir(parents=True, exist_ok=True)
    (inc / "diagnostics").mkdir(parents=True, exist_ok=True)
    (inc / "3ds.h").write_text(
        "#ifndef P5_SWAP_3DS_H\n#define P5_SWAP_3DS_H\n#define SYSCLOCK_ARM11 268000000u\n"
        "typedef uint32_t u32;\ntypedef uint64_t u64;\n#define R_FAILED(r) ((r) != 0)\n#endif\n",
        encoding="utf-8")
    (inc / "citro3d.h").write_text("#ifndef P5_SWAP_C3D_H\n#define P5_SWAP_C3D_H\n#endif\n",
                                   encoding="utf-8")
    (inc / "audio" / "audio.h").write_text(
        "#ifndef P5_SWAP_AUDIO_H\n#define P5_SWAP_AUDIO_H\n#include <stdint.h>\n"
        "void kj_audio_pmu_totals(uint64_t *, uint64_t *, uint64_t *);\n#endif\n",
        encoding="utf-8")
    (inc / "diagnostics" / "log.h").write_text(
        "#ifndef P5_SWAP_LOG_H\n#define P5_SWAP_LOG_H\nvoid kj_log(const char *fmt, ...);\n#endif\n",
        encoding="utf-8")
    # perf.h must come from the working tree; perf.c is included below from
    # ROOT/src through the include path, so the real file is under test.
    (inc / "diagnostics" / "perf.h").write_text(
        (ROOT / "src/diagnostics/perf.h").read_text(encoding="utf-8"), encoding="utf-8")
    src = tmp / "report.c"
    exe = tmp / "report.exe"
    src.write_text(REPORT_CODE, encoding="utf-8")
    subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(inc),
                    "-I", str(ROOT / "src"), "-o", str(exe), str(src)],
                   check=True)
    subprocess.run([str(exe)], check=True)


def main() -> int:
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="p5-swap-") as tmp:
        tmp = Path(tmp)
        build_and_run_renderer(tmp, cc, False)
        build_and_run_renderer(tmp, cc, True)
        build_and_run_report(tmp, cc)
    return 0


if __name__ == "__main__":
    sys.exit(main())
