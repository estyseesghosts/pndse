#!/usr/bin/env python3
"""Host tests for G3 diagnostics capture/reset separation.

The exact kj_g3_diag_capture(), kj_g3_diag_reset() and dl_profile_top()
functions are extracted from kj_g3.c and its parts and compiled with stub counters. The real
kj_g3_diag.c formatter is compiled against a stub NitroPort_Log, so the test
sees exactly which log lines a profile, opt-in pool, and normal build emit.
"""

import os
from pathlib import Path
import subprocess
import tempfile
from string import Template

ROOT = Path(__file__).resolve().parents[2]
G3 = "".join(path.read_text(encoding="utf-8")
             for path in (ROOT / "src/runtime/kj_g3_sample_internal.h",
                          ROOT / "src/runtime/kj_g3.c"))


def function(source, signature):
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


PARTS = {
    "TOP": function(G3, "static void dl_profile_top("),
    "CAPTURE": function(G3, "void kj_g3_diag_capture("),
    "RESET": function(G3, "void kj_g3_diag_reset("),
}

HARNESS = Template(r"""
#include "kj_g3_diag_internal.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Stub counters with the same names as the engine's; no live geometry. */
static uint32_t s_dl_hits, s_dl_misses, s_dl_uncacheable;
static uint32_t s_coarse_n;
static uint64_t s_coarse_total, s_coarse_decode, s_coarse_replay, s_coarse_copy, s_coarse_layout;
static dl_profile s_dl_profile[DL_PROFILE_SLOTS];
static uint32_t s_dl_profile_overflow;
static uint64_t s_dl_profile_omitted_ticks;
static uint32_t s_dl_layout_checks, s_dl_layout_steps, s_dl_layout_generic, s_dl_layout_rebuilds;
static uint32_t s_dl_key_logs, s_dl_plan_calls, s_dl_plan_words;
static uint32_t s_cull_tests, s_cull_blocks, s_cull_verts, s_cull_tris;
static uint32_t s_skipped_producers;
static uint64_t s_skipped_producer_fifo;
static uint32_t s_captured_scenes, s_discarded_scenes;
static uint64_t s_discarded_vertices, s_discarded_indices;
static uint32_t s_dl_why[8], s_dl_cov[DLC_COUNT];
static uint32_t s_arena_bytes, s_store_flushes;
#ifndef HGSS_PROFILE_OFF
static kj_g3_work s_work;
#endif
#ifdef KJ_G3_REPLAY_DIAG
static uint64_t s_replay_state_ticks, s_replay_vis_ticks;
static uint64_t s_replay_palette_ticks, s_replay_tail_ticks;
static uint64_t s_replay_compare_ticks, s_replay_capture_ticks, s_replay_dispatch_ticks;
static uint32_t s_replay_stage_samples[4];
static uint32_t s_replay_calls, s_replay_execs;
#endif

uint32_t kj_g3_dl_store_used(void) { return s_arena_bytes; }
uint32_t kj_g3_dl_store_flushes(void) { return s_store_flushes; }
void kj_g3_dl_store_reset_flushes(void) { s_store_flushes = 0; }

#define LOG_CAPACITY 8192u
static char s_log[LOG_CAPACITY];
static size_t s_log_len;
void NitroPort_Log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s_log + s_log_len, LOG_CAPACITY - s_log_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        s_log_len += (size_t)n;
        if (s_log_len >= LOG_CAPACITY) {
            s_log_len = LOG_CAPACITY - 1u;
        }
    }
    s_log[s_log_len++] = '\n';
    s_log[s_log_len] = '\0';
}
static unsigned count(const char *tag) {
    unsigned n = 0;
    for (const char *p = s_log; (p = strstr(p, tag)) != NULL; p += strlen(tag)) {
        ++n;
    }
    return n;
}

$TOP
$CAPTURE
$RESET

static void fill_window(unsigned seed) {
    s_dl_hits = 10u + seed;
    s_dl_misses = 20u + seed;
    s_dl_uncacheable = 30u + seed;
    s_arena_bytes = 4096u + seed; /* occupancy: must survive a reset */
    s_store_flushes = 2u + seed;
    s_dl_why[0] = 100u + seed;
    s_dl_why[6] = 40u + seed;
    s_dl_why[7] = 50u + seed;
    s_dl_cov[DLC_HIT] = 200u + seed;
#ifndef HGSS_PROFILE_OFF
    s_coarse_n = 7u + seed;
    s_coarse_total = 1000u + seed;
    s_coarse_decode = 400u + seed;
    s_coarse_replay = 300u + seed;
    s_coarse_copy = 200u + seed;
    s_coarse_layout = 100u + seed; /* the pre-replay state-list check */
#ifdef KJ_G3_REPLAY_DIAG
    /* Named replay buckets plus the new remainder buckets must close the
     * sampled replay total exactly: copy 200 + state/vis/palette/tail
     * 10/5/5/5 + compare/capture/dispatch 25/25/25 = replay 300. */
    s_replay_state_ticks = 10u;
    s_replay_vis_ticks = 5u;
    s_replay_palette_ticks = 5u;
    s_replay_tail_ticks = 5u;
    s_replay_compare_ticks = 25u;
    s_replay_capture_ticks = 25u;
    s_replay_dispatch_ticks = 25u;
    s_replay_calls = 5u + seed;
    s_replay_execs = 40u + seed;
#endif
    s_dl_profile_overflow = 3u + seed;
    s_dl_profile_omitted_ticks = 50u + seed;
    s_dl_layout_checks = 11u + seed;
    s_dl_layout_steps = 12u + seed;
    s_dl_layout_generic = 13u + seed;
    s_dl_layout_rebuilds = 14u + seed;
    s_dl_key_logs = 15u + seed;
    s_dl_plan_calls = 16u + seed;
    s_dl_plan_words = 17u + seed;
    s_work.calls = 1800u + seed;
    s_work.words = 2400u + seed;
    s_work.live_decodes = 1786u; /* 1786 + 2 + 3 + 4 + 5 = 1800 terminal paths */
    s_work.never_decodes = 2u;
    s_work.state_hits = 3u;
    s_work.block_hits = 4u;
    s_work.plan_calls = 5u;
    s_work.verify_hits = 6u;
    s_work.emitted_verts = 300u;
    s_work.emitted_indices = 600u;
    s_work.hot_ops = 30u;
    s_work.replay_ops = 40u;
    s_work.block_appends = 7u;
    s_work.block_cull_skips = 8u;
    s_work.whole_list_reuse = 9u;
    s_work.same_words_key_hit = 34u;
    s_work.same_words_key_miss = 12u;
    s_work.game_frames = 800u;
    s_work.pictures = 600u;
#if KJ_G3_POOL_OBSERVER
    s_work.pool_files = 41u;
    s_work.pool_content_repeat = 17u;
    s_work.pool_content_new = 24u;
    s_work.pool_slot_repeat = 9u;
    s_work.pool_content_distinct = 21u;
#endif
#ifdef KJ_G3_CULL
    s_cull_tests = 18u + seed;
    s_cull_blocks = 19u + seed;
#endif
    s_skipped_producers = 21u + seed;
    s_skipped_producer_fifo = 22u + seed;
    s_captured_scenes = 23u + seed;
    s_discarded_scenes = 24u + seed;
    s_discarded_vertices = 25u + seed;
    s_discarded_indices = 26u + seed;
    /* Two profiled sources: capture must rank them by total ticks and copy,
     * not mutate the table; reset then clears it exactly once. */
    s_dl_profile[0].samples = 5u;
    s_dl_profile[0].total = 500u + seed;
    s_dl_profile[1].samples = 3u;
    s_dl_profile[1].total = 900u + seed;
#endif
}

int main(void) {
    kj_g3_diag first;
    fill_window(0u);
    kj_g3_diag_capture(&first);
    assert(first.dl_hits == 10u && first.dl_misses == 20u && first.dl_uncacheable == 30u);
    assert(first.dl_bytes == 4096u && first.flushes == 2u);
    assert(first.why[0] == 100u && first.why[6] == 40u && first.why[7] == 50u &&
           first.cov[DLC_HIT] == 200u);
#ifndef HGSS_PROFILE_OFF
    assert(first.sample_n == 7u && first.sample_total == 1000u);
    assert(first.sample_decode == 400u && first.sample_replay == 300u);
    assert(first.sample_copy == 200u && first.sample_layout == 100u);
    assert(first.profile_top_count == 2u);
    assert(first.profile_top[0].total == 900u && first.profile_top[1].total == 500u);
    assert(s_dl_profile[0].samples == 5u && s_dl_profile[1].samples == 3u);
    assert(first.profile_overflow == 3u && first.profile_omitted_ticks == 50u);
    assert(first.layout_checks == 11u && first.key_logs == 15u);
    assert(first.plan_calls == 16u && first.plan_words == 17u);
    /* Mutually exclusive terminal paths: live + never + state + block + plan
     * is the whole window (verify is a subset of the decoded-live work). */
    assert(first.work.calls == 1800u && first.work.words == 2400u);
    assert(first.work.live_decodes + first.work.never_decodes + first.work.state_hits +
               first.work.block_hits + first.work.plan_calls == first.work.calls);
    assert(first.work.emitted_verts == 300u && first.work.emitted_indices == 600u);
    assert(first.work.same_words_key_hit == 34u && first.work.same_words_key_miss == 12u);
    assert(first.work.game_frames == 800u && first.work.pictures == 600u);
#if KJ_G3_POOL_OBSERVER
    assert(first.work.pool_files == 41u && first.work.pool_content_repeat == 17u);
    assert(first.work.pool_content_new == 24u && first.work.pool_slot_repeat == 9u);
    assert(first.work.pool_content_distinct == 21u);
#endif
#ifdef KJ_G3_CULL
    assert(first.cull_tests == 18u && first.cull_blocks == 19u);
#endif
    assert(first.skipped_producers == 21u && first.captured_scenes == 23u);
#endif

    /* Reset must not change the captured snapshot or the occupancy value. */
    kj_g3_diag_reset();
    assert(first.dl_hits == 10u && first.flushes == 2u);
    assert(kj_g3_dl_store_flushes() == 0u);
    assert(kj_g3_dl_store_used() == 4096u);
    assert(s_dl_hits == 0u && s_dl_misses == 0u && s_dl_uncacheable == 0u);
    assert(s_dl_why[0] == 0u && s_dl_why[7] == 0u && s_dl_cov[DLC_HIT] == 0u);
#ifndef HGSS_PROFILE_OFF
    assert(s_coarse_n == 0u && s_coarse_total == 0u && s_dl_profile[0].samples == 0u);
    assert(s_dl_profile[1].samples == 0u && s_dl_layout_checks == 0u);
    assert(s_captured_scenes == 0u && s_skipped_producers == 0u);
    assert(s_work.calls == 0u && s_work.emitted_verts == 0u);
    assert(s_work.game_frames == 0u && s_work.pictures == 0u);
#ifdef KJ_G3_REPLAY_DIAG
    assert(s_replay_state_ticks == 0u && s_replay_vis_ticks == 0u);
    assert(s_replay_palette_ticks == 0u && s_replay_tail_ticks == 0u);
    assert(s_replay_compare_ticks == 0u && s_replay_capture_ticks == 0u);
    assert(s_replay_dispatch_ticks == 0u && s_replay_calls == 0u);
#endif
#if KJ_G3_POOL_OBSERVER
    assert(s_work.pool_files == 0u && s_work.pool_content_repeat == 0u);
    assert(s_work.pool_content_new == 0u && s_work.pool_slot_repeat == 0u);
    assert(s_work.pool_content_distinct == 0u);
#endif
#endif

    /* Two consecutive windows are independent. */
    fill_window(1u);
    kj_g3_diag second;
    kj_g3_diag_capture(&second);
    assert(second.dl_hits == 11u && second.flushes == 3u);
    assert(second.dl_bytes == 4097u);
    assert(first.dl_hits == 10u && first.dl_bytes == 4096u);
#ifndef HGSS_PROFILE_OFF
    assert(second.profile_top_count == 2u && second.profile_top[0].total == 901u);
    assert(second.sample_total == 1001u);
#endif

    /* Formatting uses the captured snapshot, not the live counters. */
    kj_g3_diag_log(&first);
#ifdef HGSS_PROFILE_OFF
    assert(count("[dlwhy]") == 0u);
    assert(count("[dlcov]") == 0u);
    assert(count("[g3sample]") == 0u);
    assert(count("[g3work]") == 0u);
    assert(count("[g3pool]") == 0u);
#else
    assert(count("[dlwhy]") == 1u);
    assert(count("[dlcov]") == 2u);
    assert(count("[g3sample]") == 1u);
    assert(count("[g3work]") == 3u);
    assert(strstr(s_log, "large lists replayed with unchanged words 34") != NULL);
    assert(strstr(s_log, "true key misses 12") != NULL);
    assert(strstr(s_log, "per game frame: calls 2 words 3") != NULL);
    assert(strstr(s_log, "per picture: calls 3 words 4") != NULL);
    assert(strstr(s_log, "flushes 2") != NULL);
    assert(strstr(s_log, "samples 7") != NULL);
    assert(strstr(s_log, "copied or drawn") != NULL);
    /* The cull line must print from the header's own define (the replay
     * part once defined KJ_G3_CULL alone, so this cold unit never saw it). */
    assert(count("[g3cull]") == 1u);
    assert(strstr(s_log, "retained blocks tested 18 culled 19") != NULL);
#ifdef KJ_G3_REPLAY_DIAG
    /* The remainder line must name the new buckets and the accounting must
     * close: stages + compare + capture + dispatch + remainder is the
     * sampled replay total (sample_replay 300 = copy 200 + the rest 100). */
    assert(count("[g3replay]") == 1u);
    assert(strstr(s_log, "compare 25 capture 25 dispatch 25 remainder 0") != NULL);
    assert(strstr(s_log, "state 10 visibility 5 palette 5 tail 5 copy 200") != NULL);
    {
        const uint64_t accounted = first.sample_state_ticks + first.sample_vis_ticks +
                                   first.sample_palette_ticks + first.sample_tail_ticks +
                                   first.sample_copy + first.sample_compare_ticks +
                                   first.sample_capture_ticks + first.sample_dispatch_ticks;
        const uint64_t remainder =
            first.sample_replay > accounted ? first.sample_replay - accounted : 0u;
        assert(accounted + remainder == first.sample_replay);
        assert(remainder == 0u);
    }
#else
    assert(count("[g3replay]") == 0u);
#endif
#if KJ_G3_POOL_OBSERVER
    assert(count("[g3pool]") == 1u);
    assert(strstr(s_log, "files 41 content repeat 17 new 24") != NULL);
    assert(strstr(s_log, "slot repeat 9; distinct 21") != NULL);
#else
    assert(count("[g3pool]") == 0u);
#endif
#endif
    puts("PASS G3 diagnostics: capture, reset, two windows, profile/normal logging");
    return 0;
}
""").substitute(PARTS)


def compile_and_run(cc, tmp, name, profile, pool=False, replay_diag=False):
    tmp = Path(tmp)
    stub = tmp / "nitro_port.h"
    stub.write_text("#include <stdarg.h>\nvoid NitroPort_Log(const char *, ...);\n", encoding="utf-8")
    harness = tmp / (name + ".c")
    harness.write_text(HARNESS, encoding="utf-8")
    exe = tmp / (name + ".exe")
    flags = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
             "-Wno-unused-function", "-Wno-unused-variable", "-I", str(tmp),
             "-I", str(ROOT / "src"), "-I", str(ROOT / "src/runtime")]
    if not profile:
        flags += ["-DHGSS_PROFILE_OFF"]
    # No explicit -DKJ_G3_CULL: the diag header defines it, and [g3cull] must
    # print in a profile build without the test supplying the switch. This
    # regresses the old layout where only the replay part defined it and
    # kj_g3_diag.c compiled the line out.
    if pool:
        flags += ["-DKJ_G3_POOL_DIAG"]
    if replay_diag:
        flags += ["-DKJ_G3_REPLAY_DIAG"]
    subprocess.run([*flags, harness.as_posix(),
                    (ROOT / "src/runtime/kj_g3_diag.c").as_posix(),
                    "-o", exe.as_posix()], check=True)
    subprocess.run([exe.as_posix()], check=True)


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-g3diag-") as tmp:
        compile_and_run(cc, tmp, "diag_normal", False)
        compile_and_run(cc, tmp, "diag_normal_pool", False, True)
        compile_and_run(cc, tmp, "diag_profile", True)
        compile_and_run(cc, tmp, "diag_profile_pool", True, True)
        compile_and_run(cc, tmp, "diag_profile_replay", True, replay_diag=True)


if __name__ == "__main__":
    main()
