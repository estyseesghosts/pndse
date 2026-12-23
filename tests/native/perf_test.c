#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include "../../src/diagnostics/perf.c"
static uint64_t tick;
static uint32_t refresh;
uint64_t svcGetSystemTick(void) {
    return tick;
}
uint32_t C3D_FrameCounter(int n) {
    (void)n;
    return refresh;
}
void kj_log(const char *fmt, ...) {
    (void)fmt;
}
int main(void) {
    tick = 1;
    kj_perf_vblank_end();
    tick = 101;
    kj_perf_publish_begin(10);
    tick = 121;
    kj_perf_present_skipped(1);
    assert(s_game_n == 1 && s_game_logic[0] == 100 && s_hitches == 0);
    assert(s_game_active[0] == 120);
    tick = 301;
    kj_perf_publish_begin(11);
    kj_perf_add(KJ_PERF_G2D, 90);
    kj_perf_add(KJ_PERF_G3D, 60);
    kj_perf_add(KJ_PERF_PUB_PREPARE, 7);
    kj_perf_add(KJ_PERF_VB_SERVICES, 5);
    tick = 401;
    refresh = 2;
    kj_perf_publish_end(2);
    assert(s_game_n == 2 && s_game_logic[1] == 180);
    assert(s_game_active[1] == 280);
    assert(s_samples[KJ_PERF_LOGIC][0] == 180);
    assert(s_samples[KJ_PERF_G2D][0] == 30);
    assert(s_samples[KJ_PERF_PUB_PREPARE][0] == 7);
    assert(s_samples[KJ_PERF_VB_SERVICES][0] == 5);
    /* Unsampled frame: VB_UPDATE stores the full logic stage. */
    assert(s_samples[KJ_PERF_VB_UPDATE][0] == 180);
    tick = 501;
    kj_perf_publish_begin(12);
    kj_perf_add(KJ_PERF_G2D, 80);
    kj_perf_add(KJ_PERF_G3D, 50);
    tick = 601;
    refresh = 6;
    kj_perf_publish_end(3);
    assert(s_hitches == 1 && s_hitch_g2d[0] == 30 && s_hitch_g3d[0] == 50);
    assert(s_hitch_scene[0] == 12);
    /* PMU spans (Defect 10, corrected): a span shorter than one 32-bit
     * wrap is exact by plain unsigned subtraction, including across the
     * wrap; a truncated pair is never guessed into a longer interval. */
    assert(pmu_span(0x100u, 0x0F0u) == 0x10u);
    assert(pmu_span(0x10u, 0xFFFFFFF0u) == 0x20u);
    assert(pmu_span(0xFFFFFFF0u, 0xFFFFFFF0u) == 0);
    /* Probe-cost subtraction clamps at zero. */
    assert(pmu_subtract(1000u, 10u, 50u) == 500u);
    assert(pmu_subtract(100u, 10u, 50u) == 0u);
    /* Capture sampling (Defect 3): the PRNG stride advances once per
     * recorded game frame on BOTH the skipped and published paths, so
     * skipped pictures advance it identically. Roughly 1/16 of frames
     * sample (8 of the next 160 with this seed; bounds allow the exact
     * sequence to move inversely). */
    {
        unsigned sampled = 0;
        for (unsigned i = 0; i < 160; ++i) {
            if (kj_perf_capture_sampled()) {
                ++sampled;
            }
            tick += 100;
            kj_perf_publish_begin(i);
            tick += 10;
            kj_perf_present_skipped(i);
        }
        assert(sampled >= 4 && sampled <= 16);
    }
    /* Slot tagging: publishing on a sampled frame tags its window slot. */
    {
        unsigned guard = 0;
        while (!kj_perf_capture_sampled() && guard < 64) {
            tick += 100;
            kj_perf_publish_begin(guard);
            tick += 10;
            kj_perf_present_skipped(guard);
            ++guard;
        }
        assert(kj_perf_capture_sampled());
        tick += 100;
        kj_perf_publish_begin(99);
        assert(kj_perf_capture_sampled() && s_frame_capture_sampled);
        tick += 10;
        refresh += 2;
        kj_perf_publish_end(9);
        assert(s_capture_in_window[s_n == 0 ? WINDOW - 1 : s_n - 1]);
        assert(!s_frame_capture_sampled);
    }
    puts("PASS: skipped game CPU samples, display hitch count, exclusive hitch timing");
}
