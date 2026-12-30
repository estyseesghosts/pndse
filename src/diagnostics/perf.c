#ifndef HGSS_PROFILE_OFF
/*
 * perf.c: bounded in-memory frame profiler.
 *
 * Every publish records its stage ticks into a 600-publish window; at the
 * end of each window one aggregate (p50/p95/p99/max per stage, publish
 * interval in V-blanks, deadline misses) goes to the log ring, which is
 * written to SD off the hot path. A deadline miss is a publish more than two
 * refreshes after the previous one (the 30 FPS contract).
 *
 * Two intervals are kept. "emulated" counts DS V-blanks between publishes
 * and is 2 by construction under the pacing lock. "real" counts physical
 * V-blanks (C3D_FrameCounter) between presented submissions: a cadence proxy,
 * not confirmed LCD changes. Deadlines are counted on that physical refresh
 * counter (more than two refreshes between presented submissions), never on
 * emulated V-blanks. An empty submission (no target drawn) records its game
 * CPU work but neither clears the deadline nor counts as presented.
 *
 * Lost game ticks are counted explicitly: every physical refresh observed at
 * kj_ctr_vblank() beyond the one that tick represents is a tick the game did
 * not run, including refreshes discarded by the pacing resync. A stall longer
 * than 100 ms in a single stage sample is logged when it happens, tagged with
 * a latched host-read flag, and each window emits [fsstat] host filesystem
 * attribution from the self-contained API in perf.h.
 */

#include "diagnostics/perf.h"

#include "audio/audio.h"
#include "diagnostics/log.h"

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOW 600u
#define TICKS_PER_US (SYSCLOCK_ARM11 / 1000000u)

/* PMU bucket boundaries, closed at frame boundaries (see pmu_boundary). */
enum { PMU_BUCKET_LOGIC, PMU_BUCKET_WAIT, PMU_BUCKET_PUBLISH, PMU_BUCKET_COUNT };
#ifdef __3DS__
static void pmu_boundary(int next);
static void pmu_report(void);
#else
#define pmu_boundary(next) ((void)0)
#define pmu_report() ((void)0)
#endif

static uint32_t s_samples[KJ_PERF_STAGE_COUNT][WINDOW];
static uint32_t s_frame_stage[KJ_PERF_STAGE_COUNT];
static uint32_t s_interval[WINDOW];
static unsigned s_n;
static uint32_t s_game_logic[WINDOW];
static uint32_t s_game_active[WINDOW];
static unsigned s_game_n;
static uint64_t s_vblank_start, s_publish_start, s_logic_start;
static uint32_t s_vblanks_since_publish, s_misses, s_windows;
static uint32_t s_lost_ticks, s_lost_total, s_empty_presents;
static uint32_t s_last_vblank_refresh;
static bool s_have_vblank_refresh;
static bool s_any_publish;
static uint32_t s_real_interval[WINDOW];
static uint32_t s_last_real;
static uint64_t s_last_submit;
static uint32_t s_frame_time[WINDOW];
#define MAX_HITCH_LOG 12u
static uint32_t s_hitch_frame[MAX_HITCH_LOG], s_hitch_len[MAX_HITCH_LOG];
static uint32_t s_scene_serial, s_hitch_scene[MAX_HITCH_LOG];
static uint32_t s_hitch_logic[MAX_HITCH_LOG], s_hitch_g2d[MAX_HITCH_LOG],
    s_hitch_g3d[MAX_HITCH_LOG];
static uint32_t s_hitches, s_skipped;
uint32_t kj_perf_counts[KJ_COUNT_COUNT];
static uint32_t s_hitch_counts[MAX_HITCH_LOG][KJ_COUNT_COUNT];

uint64_t kj_perf_now(void) {
    return svcGetSystemTick();
}

/* Self-contained host filesystem attribution counters (contract in perf.h).
 * Maintained by the game thread only; a port's pack reader reports each
 * blocking host read and wraps fseek+fread with NitroPort_SetHostRead. */
static NitroPortFsStats s_fs_stats;
static bool s_host_read;
static bool s_host_read_seen;
/* Host read time since the last logic sample, for [stall]. */
static uint64_t s_sample_host_nanos;

void NitroPort_FsStatsSnapshot(NitroPortFsStats *out) {
    if (out != NULL) {
        *out = s_fs_stats;
    }
}

void NitroPort_FsStatsReset(void) {
    memset(&s_fs_stats, 0, sizeof(s_fs_stats));
}

void NitroPort_FsRecordRead(uint32_t bytes, uint64_t host_nanos, bool cache_miss,
                            uint64_t readahead_bytes) {
    ++s_fs_stats.reads;
    s_fs_stats.bytes += bytes;
    s_fs_stats.host_nanos += host_nanos;
    s_sample_host_nanos += host_nanos;
    if (cache_miss) {
        ++s_fs_stats.cache_misses;
    }
    s_fs_stats.readahead_bytes += readahead_bytes;
    if (host_nanos > s_fs_stats.max_read_nanos) {
        s_fs_stats.max_read_nanos = host_nanos;
    }
}

void NitroPort_SetHostRead(bool in_read) {
    s_host_read = in_read;
    if (in_read) {
        s_host_read_seen = true;
    }
}

bool NitroPort_InHostRead(void) {
    return s_host_read;
}

bool NitroPort_TakeHostRead(void) {
    const bool seen = s_host_read_seen;

    s_host_read_seen = false;
    return seen;
}

/* CAPTURE is sampled on 1/16 of game frames (hot-path Defect 3): at ~552
 * FIFO calls per hardware frame, two tick reads per outermost call cost
 * more than the stage is worth on every frame. The stride advances once
 * per game frame in record_game_logic (called by both publish_end and
 * present_skipped), and the latch records whether this frame sampled, for
 * publish_end to tag the window slot. The stride is a PRNG tested on its
 * top nibble (xorshift low bits are weak), like the coarse FIFO sampler in
 * kj_g3.c, so the sample cannot lock to periodic frame cycles. Sampled
 * frames necessarily carry the full tick-read overhead the other 15/16
 * skip -- that overhead, not sampling bias, is what the gate removes from
 * unsampled frames' logic time (LOTUS A/B, hot-path results). */
static uint32_t s_capture_seq = 0x6d2b79f5u;
static bool s_capture_sampled_frame = true;
static bool s_frame_capture_sampled;
static bool s_capture_in_window[WINDOW];

bool kj_perf_capture_sampled(void) {
#ifdef KJ_MEASURE
    /* Measure build: the sampled capture timing is the prof build's most
     * expensive probe (tick reads inside the FIFO path); the PMU buckets
     * attribute the stages instead. */
    return false;
#else
    s_frame_capture_sampled = s_capture_sampled_frame;
    return s_frame_capture_sampled;
#endif
}

static const char *const s_stage_names[KJ_PERF_STAGE_COUNT] = {
    "logic",    "capture",  "vbl_wait", "g2d",    "g3d",    "gpu_wait", "submit", "publish",
    "pub_prep", "pub_draw", "pub_rec",  "vb_svc", "vb_upd", "2d_prep",  "affine", "pub_swap",
};

/* A single stage sample this long is not game work: the worst real frames
 * top out near 100 ms of logic, and anything past that is the thread being
 * blocked or preempted (HOME menu, sleep, an SD read). Log the event when it
 * happens, with its stage and the latched host-read flag, before the
 * anonymous window maximum ages out. */
#define STALL_REPORT_TICKS (100000u * TICKS_PER_US)

void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks) {
    s_frame_stage[stage] += (uint32_t)ticks;
    if (ticks > STALL_REPORT_TICKS && stage < KJ_PERF_STAGE_COUNT) {
        const bool host_read = NitroPort_TakeHostRead();
        kj_log("[stall] %s %lu us in one sample%s (%lu us in pack reads)", s_stage_names[stage],
               (unsigned long)((uint32_t)ticks / TICKS_PER_US), host_read ? " in host read" : "",
               (unsigned long)(s_sample_host_nanos / 1000u));
    }
    if (stage == KJ_PERF_LOGIC) {
        /* The game reads files during logic only: a read belongs to the
         * sample it happened in, not to the next stall, minutes later. */
        s_host_read_seen = false;
        s_sample_host_nanos = 0;
    }
}

void kj_perf_vblank_begin(void) {
    const uint32_t refresh = C3D_FrameCounter(0);

    if (s_have_vblank_refresh) {
        const uint32_t elapsed = refresh - s_last_vblank_refresh;
        /* One refresh belongs to this tick; the rest passed with no game
         * tick (a stall, or a physical refresh discarded by resync). */
        if (elapsed > 1u) {
            s_lost_ticks += elapsed - 1u;
            s_lost_total += elapsed - 1u;
        }
    }
    s_have_vblank_refresh = true;
    s_last_vblank_refresh = refresh;
    s_vblank_start = svcGetSystemTick();
    if (s_logic_start != 0) {
        kj_perf_add(KJ_PERF_LOGIC, s_vblank_start - s_logic_start);
    }
    pmu_boundary(PMU_BUCKET_WAIT);
}

void kj_perf_vblank_end(void) {
    const uint64_t now = svcGetSystemTick();
    kj_perf_add(KJ_PERF_VBLANK_WAIT, now - s_vblank_start);
    s_logic_start = now;
    ++s_vblanks_since_publish;
    pmu_boundary(PMU_BUCKET_LOGIC);
}

void kj_perf_publish_begin(uint32_t scene_serial) {
    s_scene_serial = scene_serial;
    s_publish_start = svcGetSystemTick();
    if (s_logic_start != 0) {
        kj_perf_add(KJ_PERF_LOGIC, s_publish_start - s_logic_start);
    }
    pmu_boundary(PMU_BUCKET_PUBLISH);
}

static int cmp_u32(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* This window counts every game frame, including skipped pictures. */
static void record_game_logic(void) {
    s_capture_seq ^= s_capture_seq << 13;
    s_capture_seq ^= s_capture_seq >> 17;
    s_capture_seq ^= s_capture_seq << 5;
    s_capture_sampled_frame = (s_capture_seq >> 28) == 0;
    s_game_logic[s_game_n] = s_frame_stage[KJ_PERF_LOGIC];
    s_game_active[s_game_n] = s_frame_stage[KJ_PERF_LOGIC] + s_frame_stage[KJ_PERF_PUBLISH];
    ++s_game_n;
    if (s_game_n == WINDOW) {
        qsort(s_game_logic, WINDOW, sizeof(s_game_logic[0]), cmp_u32);
        kj_log("[gamecpu] 600 game frames, logic us p50 %lu p95 %lu p99 %lu max %lu (includes "
               "preemption; excludes V-blank wait)",
               (unsigned long)(s_game_logic[WINDOW / 2] / TICKS_PER_US),
               (unsigned long)(s_game_logic[WINDOW * 95 / 100] / TICKS_PER_US),
               (unsigned long)(s_game_logic[WINDOW * 99 / 100] / TICKS_PER_US),
               (unsigned long)(s_game_logic[WINDOW - 1] / TICKS_PER_US));
        s_game_n = 0;
        qsort(s_game_active, WINDOW, sizeof(s_game_active[0]), cmp_u32);
        kj_log("[gamecpu] active logic+publish us p50 %lu p95 %lu p99 %lu max %lu "
               "(includes skipped pictures and GPU wait; excludes V-blank wait; stages overlap)",
               (unsigned long)(s_game_active[WINDOW / 2] / TICKS_PER_US),
               (unsigned long)(s_game_active[WINDOW * 95 / 100] / TICKS_PER_US),
               (unsigned long)(s_game_active[WINDOW * 99 / 100] / TICKS_PER_US),
               (unsigned long)(s_game_active[WINDOW - 1] / TICKS_PER_US));
    }
}

/* Main-thread PMU accounting (hot-path Defect 10, corrected by the
 * 2026-12-07 instrumentation review). The ARM11 counters are 32-bit;
 * a 600-publish window is ~29 s = ~7.8 G cycles, so a value read only at
 * window boundaries cannot be unwrapped (the truncated pair cannot tell
 * 3.5 G from 7.8 G). Instead every read is at a frame boundary, at most
 * one frame apart: the low 32 bits of the difference ARE the elapsed
 * count, and they are summed into 64 bits. The sums are exact for any
 * window length.
 *
 * The same reads attribute time to three buckets (logic work, V-blank
 * wait, publish) so the misses can be assigned to stages, not just the
 * window. Audio runs on this core and programs the same event registers
 * (audio.c pmu_begin); its cumulative totals are subtracted from the
 * window report, sampled at the same boundaries. The counters are never
 * reset or disabled here: audio's [sndpmu] windows read the same
 * registers. Programming is best-effort -- audio init may already have
 * enabled them, and a second ENABLE fails on hardware (hg-04 run 5). A
 * failed GET_VALUE logs one unavailable line and stops the buckets; an
 * all-zero delta (emulator stub) prints zeros rather than being silently
 * dropped, so a LOTUS run is visibly not hardware data.
 *
 * The back-to-back cost of a read triple is measured once per window and
 * subtracted from the sums (a lower bound: boundary reads run cold).
 * A span that disagrees with its full 64-bit difference marks the window
 * invalid instead of silently reporting a wrapped number. */

/* Exact span of a 32-bit PMU counter between two reads less than one wrap
 * apart (plain unsigned subtraction handles the wrap). */
static inline uint32_t pmu_span(uint32_t now, uint32_t prev) {
    return now - prev;
}

/* A summed counter minus the measured cost of the reads that produced it,
 * clamped at zero. */
static inline uint64_t pmu_subtract(uint64_t sum, uint64_t per_read, uint32_t reads) {
    const uint64_t cost = per_read * (uint64_t)reads;
    return sum > cost ? sum - cost : 0;
}

#ifdef __3DS__

enum { PMU_CYCLES, PMU_ICACHE, PMU_REG1 };

#ifdef KJ_PMU_STALL
/* Profiling variant: reg 1 counts fetch stalls instead of D-cache read
 * misses, and audio leaves the counters to this thread (audio.c). */
#define PMU_REG1_EVENT PERFCOUNTEREVT_CORE_STALL_BY_LACK_OF_INST
#define PMU_REG1_NAME "fetch_stall"
#else
#define PMU_REG1_EVENT PERFCOUNTEREVT_CORE_DATA_CACHE_READ_MISS
#define PMU_REG1_NAME "dcache_read_miss"
#endif

static const u32 s_pmu_regs[3] = {
    PERFCOUNTERREG_CORE_CYCLE_COUNTER,
    PERFCOUNTERREG_CORE_COUNT_REG_0,
    PERFCOUNTERREG_CORE_COUNT_REG_1,
};
static u64 s_pmu_prev[3];
static u64 s_pmu_sum[PMU_BUCKET_COUNT][3];
static u64 s_pmu_audio_prev[3];
static bool s_pmu_audio_base;
static uint32_t s_pmu_reads;
static int s_pmu_open = PMU_BUCKET_LOGIC;
static bool s_pmu_ready;
static bool s_pmu_failed;
static bool s_pmu_invalid;
static uint32_t s_pmu_windows;

static bool pmu_read(u64 out[3]) {
    for (int i = 0; i < 3; ++i) {
        if (R_FAILED(
                svcControlPerformanceCounter(&out[i], PERFCOUNTEROP_GET_VALUE, s_pmu_regs[i], 0))) {
            return false;
        }
    }
    return true;
}

/* Best effort: never resets, so audio's cumulative totals stay valid. */
static void pmu_program(void) {
    u64 unused;
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_ENABLE, 0, 0);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_VIRTUAL_COUNTER_ENABLED, true, 0);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_0,
                                 PERFCOUNTEREVT_CORE_INST_CACHE_MISS);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_1,
                                 PMU_REG1_EVENT);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT,
                                 PERFCOUNTERREG_CORE_CYCLE_COUNTER,
                                 PERFCOUNTEREVT_CORE_CYCLE_COUNT);
}

/* Close the open bucket and open `next`. */
static void pmu_boundary(int next) {
    if (s_pmu_failed) {
        return;
    }
    if (!s_pmu_ready) {
        pmu_program();
        if (!pmu_read(s_pmu_prev)) {
            kj_log("[perf] pmu unavailable (main-thread buckets skipped)");
            s_pmu_failed = true;
            return;
        }
        s_pmu_ready = true;
        s_pmu_open = next;
        kj_log("[perf] pmu buckets: reg0 icache_miss, reg1 %s, cycle counter", PMU_REG1_NAME);
        return;
    }
    u64 now[3];
    if (!pmu_read(now)) {
        s_pmu_failed = true;
        return;
    }
    for (int i = 0; i < 3; ++i) {
        const uint32_t d = pmu_span((uint32_t)now[i], (uint32_t)s_pmu_prev[i]);
        /* A real 64-bit virtual counter must agree with the low-32 span
         * inside one wrap; disagreement means an interval over 2^32. */
        if (now[i] >= s_pmu_prev[i] && now[i] - s_pmu_prev[i] != d) {
            s_pmu_invalid = true;
        }
        s_pmu_sum[s_pmu_open][i] += d;
        s_pmu_prev[i] = now[i];
    }
    s_pmu_open = next;
    ++s_pmu_reads;
}

static void pmu_report(void) {
    if (!s_pmu_ready || s_pmu_failed) {
        return;
    }
    /* Cost of one read triple, measured with the counters themselves. */
    u64 a[3], b[3], junk[3];
    if (!pmu_read(a)) {
        return;
    }
    for (int i = 0; i < 64; ++i) {
        if (!pmu_read(junk)) {
            return;
        }
    }
    if (!pmu_read(b)) {
        return;
    }
    u64 probe[3];
    for (int i = 0; i < 3; ++i) {
        probe[i] = (uint64_t)pmu_span((uint32_t)b[i], (uint32_t)a[i]) / 64u;
    }
    /* The probe advanced the counters outside every bucket: rebaseline. */
    if (!pmu_read(s_pmu_prev)) {
        return;
    }

    u64 raw[3] = {0, 0, 0};
    for (int k = 0; k < PMU_BUCKET_COUNT; ++k) {
        for (int i = 0; i < 3; ++i) {
            raw[i] += s_pmu_sum[k][i];
        }
    }
    u64 audio[3] = {0, 0, 0}, audio_delta[3] = {0, 0, 0};
    kj_audio_pmu_totals(&audio[0], &audio[1], &audio[2]);
    if (s_pmu_audio_base) {
        for (int i = 0; i < 3; ++i) {
            audio_delta[i] = pmu_span((uint32_t)audio[i], (uint32_t)s_pmu_audio_prev[i]);
        }
    }
    s_pmu_audio_base = true;
    for (int i = 0; i < 3; ++i) {
        s_pmu_audio_prev[i] = audio[i];
    }
    u64 net[3];
    for (int i = 0; i < 3; ++i) {
        net[i] = pmu_subtract(pmu_subtract(raw[i], probe[i], s_pmu_reads), audio_delta[i], 1);
    }

    ++s_pmu_windows;
    kj_log("[perf] pmu buckets raw cyc/ic/%s: logic %llu/%llu/%llu wait %llu/%llu/%llu publish "
           "%llu/%llu/%llu",
           PMU_REG1_NAME, (unsigned long long)s_pmu_sum[PMU_BUCKET_LOGIC][0],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_LOGIC][1],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_LOGIC][2],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_WAIT][0],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_WAIT][1],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_WAIT][2],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_PUBLISH][0],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_PUBLISH][1],
           (unsigned long long)s_pmu_sum[PMU_BUCKET_PUBLISH][2]);
    kj_log("[perf] pmu window %lu raw cyc %llu ic %llu %s %llu | audio cyc %llu ic %llu dc %llu | "
           "net cyc %llu ic %llu %s %llu | probe %llu/%llu/%llu x %lu | invalid %lu",
           (unsigned long)s_pmu_windows, (unsigned long long)raw[0], (unsigned long long)raw[1],
           PMU_REG1_NAME, (unsigned long long)raw[2], (unsigned long long)audio_delta[0],
           (unsigned long long)audio_delta[1], (unsigned long long)audio_delta[2],
           (unsigned long long)net[0], (unsigned long long)net[1], PMU_REG1_NAME,
           (unsigned long long)net[2], (unsigned long long)probe[0], (unsigned long long)probe[1],
           (unsigned long long)probe[2], (unsigned long)s_pmu_reads, (unsigned long)s_pmu_invalid);

    memset(s_pmu_sum, 0, sizeof(s_pmu_sum));
    s_pmu_reads = 0;
    s_pmu_invalid = false;
}

/* Boot-time validation of the counters against known code footprints
 * (coffeepot ctr/benchmarks/icachebench: a loop that fits in the 16 KiB
 * I-cache barely misses; a 32 KiB straight-line body must miss about once
 * per 32-byte line). If the counters do not show that shape, the session's
 * PMU numbers are not trustworthy and the log says so before any run. */
#define KJ_PMU_STR2(x) #x
#define KJ_PMU_STR(x) KJ_PMU_STR2(x)
#define KJ_PMU_LOOP(name, kib)                                                                     \
    __asm__(".pushsection .text,\"ax\",%progbits\n"                                                \
            ".arm\n.balign 32\n.type " #name ", %function\n.global " #name "\n" #name ":\n"        \
            ".rept " KJ_PMU_STR(kib * 64) "\n"                                                     \
                                          "add r0, r0, #1\nadd r1, r1, #1\n"                       \
                                          "add r2, r2, #1\nadd r3, r3, #1\n"                       \
                                          ".endr\nbx lr\n.size " #name ", . - " #name              \
                                          "\n.popsection\n");                                      \
    extern void name(void)

KJ_PMU_LOOP(kj_pmu_loop_4k, 4);
KJ_PMU_LOOP(kj_pmu_loop_32k, 32);

void kj_perf_pmu_selftest(void) {
    struct {
        void (*fn)(void);
        unsigned kib;
        const char *name;
    } const variants[2] = {{kj_pmu_loop_4k, 4, "4k"}, {kj_pmu_loop_32k, 32, "32k"}};
    enum { CALLS = 32 };

    pmu_program();
    for (unsigned v = 0; v < 2; ++v) {
        u64 c0, m0, c1, m1;
        variants[v].fn(); /* warm up */
        if (R_FAILED(svcControlPerformanceCounter(&c0, PERFCOUNTEROP_GET_VALUE,
                                                  PERFCOUNTERREG_CORE_CYCLE_COUNTER, 0)) ||
            R_FAILED(svcControlPerformanceCounter(&m0, PERFCOUNTEROP_GET_VALUE,
                                                  PERFCOUNTERREG_CORE_COUNT_REG_0, 0))) {
            kj_log("[pmuprobe] counters unavailable (selftest skipped)");
            return;
        }
        for (int i = 0; i < CALLS; ++i) {
            variants[v].fn();
        }
        if (R_FAILED(svcControlPerformanceCounter(&c1, PERFCOUNTEROP_GET_VALUE,
                                                  PERFCOUNTERREG_CORE_CYCLE_COUNTER, 0)) ||
            R_FAILED(svcControlPerformanceCounter(&m1, PERFCOUNTEROP_GET_VALUE,
                                                  PERFCOUNTERREG_CORE_COUNT_REG_0, 0))) {
            kj_log("[pmuprobe] counters unavailable (selftest skipped)");
            return;
        }
        const uint32_t cycles = pmu_span((uint32_t)c1, (uint32_t)c0);
        const uint32_t misses = pmu_span((uint32_t)m1, (uint32_t)m0);
        const uint64_t insns = (uint64_t)CALLS * (variants[v].kib * 256u + 1u);
        kj_log("[pmuprobe] %s loop: %lu cycles/call, %lu icache misses/call, %llu mcyc/insn "
               "(expected: 4k ~0 misses, 32k ~1024 misses/call)",
               variants[v].name, (unsigned long)(cycles / CALLS), (unsigned long)(misses / CALLS),
               (unsigned long long)((uint64_t)cycles * 1000u / insns));
    }
}

#endif /* __3DS__ */

#ifndef __3DS__
void kj_perf_pmu_selftest(void) {
}
#endif

/* Exact rank selection by Hoare partitioning with a median-of-three pivot.
 * Report percentiles need four ranks, not a sorted array: three narrowing
 * selections plus one max scan replace a full qsort and a 600-word copy for
 * every stage, which is where the [perfrep] main-thread cost lives. */
static uint32_t select_rank(uint32_t *a, int n, int rank) {
    int lo = 0, hi = n - 1;

    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        int i, j;
        uint32_t pivot;

        if (a[lo] > a[mid]) {
            const uint32_t t = a[lo];
            a[lo] = a[mid];
            a[mid] = t;
        }
        if (a[mid] > a[hi]) {
            const uint32_t t = a[mid];
            a[mid] = a[hi];
            a[hi] = t;
        }
        if (a[lo] > a[mid]) {
            const uint32_t t = a[lo];
            a[lo] = a[mid];
            a[mid] = t;
        }
        pivot = a[mid];
        i = lo;
        j = hi;
        for (;;) {
            while (a[i] < pivot) {
                ++i;
            }
            while (a[j] > pivot) {
                --j;
            }
            if (i >= j) {
                break;
            }
            {
                const uint32_t t = a[i];
                a[i] = a[j];
                a[j] = t;
            }
            ++i;
            --j;
        }
        if (rank <= j) {
            hi = j;
        } else {
            lo = j + 1;
        }
    }
    return a[rank];
}

static void stage_report(int s, const uint32_t *values, unsigned n) {
    uint32_t buf[WINDOW];
    uint32_t max = 0u;
    const unsigned r50 = n / 2u, r95 = n * 95u / 100u, r99 = n * 99u / 100u;

    if (n == 0u) {
        return;
    }
    memcpy(buf, values, n * sizeof(buf[0]));
    for (unsigned i = 0u; i < n; ++i) {
        if (buf[i] > max) {
            max = buf[i];
        }
    }
    /* p99 fixes the upper partition, p95 the next, p50 the median. */
    {
        const uint32_t p99 = select_rank(buf, (int)n, (int)r99);
        const uint32_t p95 = select_rank(buf, (int)r95 + 1, (int)r95);
        const uint32_t p50 = select_rank(buf, (int)r50 + 1, (int)r50);
        kj_log("[perf] %-8s us p50 %5lu p95 %5lu p99 %5lu max %5lu", s_stage_names[s],
               (unsigned long)(p50 / TICKS_PER_US), (unsigned long)(p95 / TICKS_PER_US),
               (unsigned long)(p99 / TICKS_PER_US), (unsigned long)(max / TICKS_PER_US));
    }
}

static void report(void) {
    static uint32_t sorted[WINDOW];

    for (int s = 0; s < KJ_PERF_STAGE_COUNT; ++s) {
        /* Sampled-frame percentiles (hot-path Defects 3+9): only the slots
         * publish_end tagged as sampled carry a measurement; the rest are
         * structural zeros. VB_UPDATE (logic minus capture) shares this
         * branch. No x16 factor: a percentile of per-frame samples is not a
         * window sum. */
        if (s == KJ_PERF_CAPTURE || s == KJ_PERF_VB_UPDATE) {
            static uint32_t sampled[WINDOW];
            unsigned n = 0;

            for (unsigned i = 0; i < WINDOW; ++i) {
                if (s_capture_in_window[i]) {
                    sampled[n++] = s_samples[s][i];
                }
            }
            stage_report(s, sampled, n);
            continue;
        }
        stage_report(s, s_samples[s], WINDOW);
    }
    pmu_report();
    memcpy(sorted, s_interval, sizeof(sorted));
    qsort(sorted, WINDOW, sizeof(sorted[0]), cmp_u32);
    kj_log("[perf] window %lu: %u publishes, emulated interval (vblanks) p50 %lu max %lu, "
           "misses %lu, lost ticks %lu (total %lu)",
           (unsigned long)++s_windows, WINDOW, (unsigned long)sorted[WINDOW / 2],
           (unsigned long)sorted[WINDOW - 1], (unsigned long)s_misses, (unsigned long)s_lost_ticks,
           (unsigned long)s_lost_total);
    s_misses = 0;
    s_lost_ticks = 0;
    {
        uint32_t hist[5] = {0, 0, 0, 0, 0};
        for (unsigned i = 0; i < WINDOW; ++i) {
            const uint32_t v = s_real_interval[i];
            if (v == 0xFFFFFFFFu) {
                continue; /* empty submission: not a presented picture */
            }
            ++hist[v >= 4 ? 4 : v];
        }
        memcpy(sorted, s_frame_time, sizeof(sorted));
        qsort(sorted, WINDOW, sizeof(sorted[0]), cmp_u32);
        kj_log("[frame] submission interval (refreshes; LCD unobserved) 0:%lu 1:%lu 2:%lu 3:%lu "
               "4+:%lu; hitches %lu, "
               "presents skipped %lu, empty submissions %lu; frame time us p50 %lu p99 %lu max %lu",
               (unsigned long)hist[0], (unsigned long)hist[1], (unsigned long)hist[2],
               (unsigned long)hist[3], (unsigned long)hist[4], (unsigned long)s_hitches,
               (unsigned long)s_skipped, (unsigned long)s_empty_presents,
               (unsigned long)(sorted[WINDOW / 2] / TICKS_PER_US),
               (unsigned long)(sorted[WINDOW * 99 / 100] / TICKS_PER_US),
               (unsigned long)(sorted[WINDOW - 1] / TICKS_PER_US));
        const uint32_t shown = s_hitches < MAX_HITCH_LOG ? s_hitches : MAX_HITCH_LOG;
        if (shown > 0) {
            char line[640];
            int n = snprintf(line, sizeof(line),
                             "[frame] hitches, game frame(refreshes logic/g2d/g3d ms):");
            for (uint32_t i = 0; i < shown && n > 0 && n < (int)sizeof(line); ++i) {
                n += snprintf(line + n, sizeof(line) - (size_t)n, " %lu(%lu %lu/%lu/%lu)",
                              (unsigned long)s_hitch_frame[i], (unsigned long)s_hitch_len[i],
                              (unsigned long)(s_hitch_logic[i] / TICKS_PER_US / 1000u),
                              (unsigned long)(s_hitch_g2d[i] / TICKS_PER_US / 1000u),
                              (unsigned long)(s_hitch_g3d[i] / TICKS_PER_US / 1000u));
            }
            kj_log("%s", line);
            for (uint32_t i = 0; i < shown; ++i) {
                const uint32_t *k = s_hitch_counts[i];
                kj_log("[frame]   %lu scene %lu: tile conv %lu, spans %lu, quads %lu, tex uploads "
                       "%lu, "
                       "tex bytes compared %lu",
                       (unsigned long)s_hitch_frame[i], (unsigned long)s_hitch_scene[i],
                       (unsigned long)k[KJ_COUNT_TILE_CONV], (unsigned long)k[KJ_COUNT_SPANS],
                       (unsigned long)k[KJ_COUNT_QUADS], (unsigned long)k[KJ_COUNT_TEX_UPLOAD],
                       (unsigned long)k[KJ_COUNT_TEX_BYTES]);
            }
        }
        s_hitches = 0;
        s_skipped = 0;
        s_empty_presents = 0;
    }
}

static void note_hitch(uint32_t game_frame, uint32_t refreshes) {
    if (s_hitches < MAX_HITCH_LOG) {
        s_hitch_frame[s_hitches] = game_frame;
        s_hitch_scene[s_hitches] = s_scene_serial;
        s_hitch_len[s_hitches] = refreshes;
        s_hitch_logic[s_hitches] = s_frame_stage[KJ_PERF_LOGIC];
        s_hitch_g2d[s_hitches] = s_frame_stage[KJ_PERF_G2D];
        s_hitch_g3d[s_hitches] = s_frame_stage[KJ_PERF_G3D];
        memcpy(s_hitch_counts[s_hitches], kj_perf_counts, sizeof(kj_perf_counts));
    }
    ++s_hitches;
}

void kj_perf_present_skipped(uint32_t game_frame) {
    ++s_skipped;
    (void)game_frame;
    pmu_boundary(PMU_BUCKET_LOGIC);
    kj_perf_add(KJ_PERF_PUBLISH, svcGetSystemTick() - s_publish_start);
    record_game_logic();
    s_frame_capture_sampled = false;
    memset(s_frame_stage, 0, sizeof(s_frame_stage));
    memset(kj_perf_counts, 0, sizeof(kj_perf_counts));
    s_logic_start = svcGetSystemTick();
}

/* Shared tail of a published or empty submission: close PUBLISH, derive the
 * report-only stages, store the window slot and report at the boundary. */
static void close_submission(uint32_t game_frame, uint32_t real_interval) {
    kj_perf_add(KJ_PERF_PUBLISH, svcGetSystemTick() - s_publish_start);
    /* VB_UPDATE: non-capture logic on sampled frames (Defect 9). On
     * unsampled frames the stored value is the full logic stage and the
     * report's sampled branch excludes it. */
    {
        const uint32_t logic = s_frame_stage[KJ_PERF_LOGIC];
        const uint32_t capture = s_frame_stage[KJ_PERF_CAPTURE];
        s_frame_stage[KJ_PERF_VB_UPDATE] =
            s_frame_capture_sampled ? (logic > capture ? logic - capture : 0u) : logic;
    }
    /* kj_g3d_draw runs inside the screen draw: report g2d exclusive of it,
     * so logic + g2d + g3d + gpu_wait + submit is not double-counted. */
    {
        uint32_t *g2d = &s_frame_stage[KJ_PERF_G2D];
        const uint32_t g3d = s_frame_stage[KJ_PERF_G3D];
        *g2d = *g2d > g3d ? *g2d - g3d : 0u;
    }
    /* real_interval == 0xFFFFFFFFu marks an empty submission: no deadline
     * check, no hitch and no clear of the outstanding deadline. */
    if (real_interval != 0xFFFFFFFFu) {
        if (s_any_publish && real_interval != 2u) {
            note_hitch(game_frame, real_interval);
        }
        if (s_any_publish && real_interval > 2u) {
            ++s_misses;
        }
        s_any_publish = true;
        s_vblanks_since_publish = 0u;
    }
    record_game_logic();
    memset(kj_perf_counts, 0, sizeof(kj_perf_counts));
    for (int s = 0; s < KJ_PERF_STAGE_COUNT; ++s) {
        s_samples[s][s_n] = s_frame_stage[s];
        s_frame_stage[s] = 0;
    }
    s_capture_in_window[s_n] = s_frame_capture_sampled;
    s_frame_capture_sampled = false;
    s_interval[s_n] = s_vblanks_since_publish;
    if (++s_n == WINDOW) {
        s_n = 0;
        /* Profiler overhead, measured separately: this is not game or
         * render work and is deliberately logged after PUBLISH was closed. */
        const uint64_t report_start = svcGetSystemTick();
        report();
        kj_log("[perfrep] report %llu us per %u-submission window "
               "(profiler overhead, not game/render work)",
               (unsigned long long)((svcGetSystemTick() - report_start) / TICKS_PER_US),
               (unsigned)WINDOW);
        /* Window delta: host filesystem work behind the game's reads, so a
         * 100-700 ms main-thread stall can be split between SD and CPU. */
        {
            NitroPortFsStats fs;

            NitroPort_FsStatsSnapshot(&fs);
            NitroPort_FsStatsReset();
            kj_log("[fsstat] reads %lu bytes %llu host_us %llu cache_miss %lu "
                   "readahead_bytes %llu max_read_us %llu",
                   (unsigned long)fs.reads, (unsigned long long)fs.bytes,
                   (unsigned long long)(fs.host_nanos / 1000u), (unsigned long)fs.cache_misses,
                   (unsigned long long)fs.readahead_bytes,
                   (unsigned long long)(fs.max_read_nanos / 1000u));
            if (NitroPort_FsReport != NULL) {
                NitroPort_FsReport();
            }
        }
    }
    s_logic_start = svcGetSystemTick();
}

void kj_perf_publish_end(uint32_t game_frame) {
    pmu_boundary(PMU_BUCKET_LOGIC);
    const uint64_t now = svcGetSystemTick();
    const uint32_t real = C3D_FrameCounter(0);
    /* Honest deadlines: physical refreshes between presented submissions,
     * not emulated DS V-blanks, which a blocking stall can leave at 2. */
    const uint32_t real_interval = s_any_publish ? real - s_last_real : 2u;
    s_real_interval[s_n] = real_interval;
    s_frame_time[s_n] = s_any_publish ? (uint32_t)(now - s_last_submit) : 0u;
    s_last_real = real;
    s_last_submit = now;
    close_submission(game_frame, real_interval);
}

void kj_perf_publish_empty(uint32_t game_frame) {
    pmu_boundary(PMU_BUCKET_LOGIC);
    ++s_empty_presents;
    /* No target was drawn: the previous picture stays on screen. Do not
     * touch s_last_real, s_last_submit, s_vblanks_since_publish or s_misses;
     * the deadline stays open until a picture is really presented. */
    s_real_interval[s_n] = 0xFFFFFFFFu;
    s_frame_time[s_n] = 0u;
    close_submission(game_frame, 0xFFFFFFFFu);
}

#endif
