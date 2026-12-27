/*
 * picture_cadence_test.c: host tests for the optional 30 Hz picture cadence.
 *
 * Exercises the pure cadence observer and the combined single skip decision
 * used by renderer.c: 60 Hz publish cadence, field 2+ V-blank cadence and
 * transitions, fallback publishes, pending/repeating captures, input scripts,
 * lag/fast-forward semantics and the default-off port option.
 */
#include "runtime/kj_capture_rules.h"
#include "runtime/kj_port.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define FAIL(...)                                                                                  \
    do {                                                                                           \
        fprintf(stderr, "FAIL picture_cadence: ");                                                 \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fprintf(stderr, "\n");                                                                     \
        exit(EXIT_FAILURE);                                                                        \
    } while (0)

static void expect(bool cond, const char *what) {
    if (!cond) {
        FAIL("%s", what);
    }
}

typedef struct sim {
    kj_picture_cadence cadence;
    bool enabled;
    bool skipped_last;
    bool pending_skip;
    uint32_t shown;
    uint32_t skipped;
    uint32_t max_consecutive_skips;
    uint32_t consecutive_skips;
} sim;

static void sim_init(sim *s, bool enabled) {
    kj_picture_cadence_init(&s->cadence);
    s->enabled = enabled;
    s->skipped_last = false;
    s->pending_skip = false;
    s->shown = 0u;
    s->skipped = 0u;
    s->max_consecutive_skips = 0u;
    s->consecutive_skips = 0u;
}

static bool sim_publish(sim *s, uint32_t vblank, bool fallback, bool capture_armed,
                        uint32_t pacing_behind, bool script_active, uint32_t speed) {
    const bool due = kj_picture_cadence_observe(&s->cadence, s->enabled, vblank, fallback);
    if (s->pending_skip) {
        s->skipped_last = true;
        ++s->skipped;
        ++s->consecutive_skips;
        if (s->consecutive_skips > s->max_consecutive_skips) {
            s->max_consecutive_skips = s->consecutive_skips;
        }
    } else {
        s->skipped_last = false;
        ++s->shown;
        s->consecutive_skips = 0u;
    }
    s->pending_skip = kj_capture_skip_picture_cadence(capture_armed, pacing_behind, s->skipped_last,
                                                      script_active, speed, due);
    return due;
}

static void test_default_off(void) {
    const kj_port_desc port = {0};
    kj_picture_cadence cadence;
    sim s;

    expect(!port.thirty_hz_pictures, "port option defaults off");
    kj_picture_cadence_init(&cadence);
    for (uint32_t v = 1u; v <= 16u; ++v) {
        expect(!kj_picture_cadence_observe(&cadence, false, v, false),
               "disabled cadence never becomes due");
    }
    sim_init(&s, false);
    for (uint32_t v = 1u; v <= 20u; ++v) {
        expect(!sim_publish(&s, v, false, false, 0u, false, 1u),
               "default-off publish has no cadence slot");
    }
    expect(s.shown == 20u && s.skipped == 0u, "default-off shows every publish");
    expect(!s.pending_skip, "default-off schedules no dry scene");
}

static void test_cadence_60hz(void) {
    sim s;

    sim_init(&s, true);
    for (uint32_t v = 1u; v <= 20u; ++v) {
        (void)sim_publish(&s, v, false, false, 0u, false, 1u);
    }
    expect(s.shown == 11u && s.skipped == 9u, "steady 60 Hz publishes show alternate pictures");
    expect(s.max_consecutive_skips == 1u, "cadence never skips two pictures in a row");
    /* The first two one-VBlank intervals establish the cadence; the dry slot
     * starts after them, then alternates. */
    expect(!s.pending_skip, "a fresh 60 Hz run ends after a skipped picture");
    {
        sim t;
        sim_init(&t, true);
        expect(!sim_publish(&t, 1u, false, false, 0u, false, 1u), "first publish unknown");
        expect(!sim_publish(&t, 2u, false, false, 0u, false, 1u), "one interval not enough");
        expect(sim_publish(&t, 3u, false, false, 0u, false, 1u), "second interval establishes");
        expect(t.pending_skip, "established cadence schedules the next dry scene");
        (void)sim_publish(&t, 4u, false, false, 0u, false, 1u);
        expect(t.skipped == 1u && !t.pending_skip, "dry publish consumes the slot");
        (void)sim_publish(&t, 5u, false, false, 0u, false, 1u);
        expect(t.shown == 4u && t.pending_skip, "captured publish arms the next dry slot");
    }
}

static void test_pending_captures(void) {
    kj_capture_latch latch;
    kj_frame_capture run;
    uint32_t reg = 0x81330010u;
    const uint32_t blur = 0xC0330000u | (4u << 8) | 12u;
    sim s;

    kj_capture_latch_init(&latch);
    sim_init(&s, true);
    for (uint32_t v = 1u; v <= 3u; ++v) {
        (void)sim_publish(&s, v, false, false, 0u, false, 1u);
    }
    expect(s.pending_skip, "capture test starts on the dry slot");

    /* Arm during the dry V-blank: the publish still latches DISPCAPCNT even
     * though the dry picture is not drawn, and the pending capture protects
     * the next scene from the cadence slot. */
    expect(!kj_capture_latch_publish(&latch, reg, 0x60000u, 0x20000u, &run),
           "arming publish does not run the capture");
    expect(kj_capture_latch_needs_picture(&latch), "pending one-shot needs its picture");
    expect(sim_publish(&s, 4u, false, kj_capture_latch_needs_picture(&latch), 0u, false, 1u),
           "cadence is still established on the arming publish");
    expect(s.skipped == 1u && !s.pending_skip,
           "dry publish still latched; next picture is captured");
    kj_capture_vblank_clear(&latch, &reg);
    expect((reg & KJ_CAP_ENABLE) == 0u, "enable clears at next V-blank");
    expect(kj_capture_latch_publish(&latch, reg, 0x60000u, 0x20000u, &run) && run.active,
           "latched capture runs on the next publish");
    expect(!kj_capture_latch_needs_picture(&latch), "one-shot done after execution");
    expect(sim_publish(&s, 5u, false, kj_capture_latch_needs_picture(&latch), 0u, false, 1u),
           "capture execution publish keeps the cadence observation");
    expect(s.shown == 4u && s.skipped == 1u && s.pending_skip,
           "shown capture picture; cadence moves to dry next");

    /* A one-shot capture is never skipped even when cadence_due is true. */
    expect(!kj_capture_skip_picture_cadence(true, 0u, false, false, 1u, true),
           "armed capture beats the cadence slot");
    expect(!kj_capture_skip_picture_cadence(true, 5u, true, false, 4u, true),
           "armed capture beats lag/fast/skipped_last too");

    /* Repeating motion blur: the first capture needs its picture; once seeded
     * the cadence slot may drop later ones. */
    kj_capture_latch_init(&latch);
    kj_capture_latch_set_repeats(&latch, true);
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(kj_capture_latch_needs_picture(&latch), "first repeating capture needs picture");
    reg = blur;
    kj_capture_vblank_clear(&latch, &reg);
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(run.active && !kj_capture_latch_needs_picture(&latch),
           "later repeating capture may be dropped");
    expect(kj_capture_skip_picture_cadence(false, 0u, false, false, 1u, true),
           "seeded repeating capture does not hold the cadence slot");
}

static void test_field_transitions(void) {
    sim s;
    sim t;

    /* Field publishes every two V-blanks: cadence never adds a dry skip. */
    sim_init(&s, true);
    for (uint32_t i = 0u; i < 12u; ++i) {
        expect(!sim_publish(&s, 1u + 2u * i, false, false, 0u, false, 1u),
               "field 2-VBlank cadence adds no slot");
    }
    expect(s.shown == 12u && s.skipped == 0u, "field keeps every publish picture");
    expect(!s.pending_skip, "field never arms a cadence dry scene");

    /* Field -> 60 Hz: the field publishes reset the run, so the first 60 Hz
     * scene is still captured and only a later one takes the dry slot. */
    sim_init(&t, true);
    (void)sim_publish(&t, 1u, false, false, 0u, false, 1u);
    (void)sim_publish(&t, 3u, false, false, 0u, false, 1u);
    (void)sim_publish(&t, 5u, false, false, 0u, false, 1u);
    expect(t.shown == 3u && !t.pending_skip, "field transition starts clean");
    expect(!sim_publish(&t, 6u, false, false, 0u, false, 1u),
           "first 60 Hz publish does not establish cadence");
    expect(t.shown == 4u && !t.pending_skip, "first 60 Hz scene is shown");
    expect(sim_publish(&t, 7u, false, false, 0u, false, 1u),
           "second 60 Hz interval establishes cadence");
    expect(t.shown == 5u && t.skipped == 0u, "second 60 Hz scene is shown");
    expect(t.pending_skip, "now the next scene is dry");
    (void)sim_publish(&t, 8u, false, false, 0u, false, 1u);
    expect(t.skipped == 1u && !t.pending_skip, "dry slot consumed after transition");
    (void)sim_publish(&t, 9u, false, false, 0u, false, 1u);
    expect(t.shown == 6u && t.skipped == 1u, "third 60 Hz scene is shown");

    /* 60 Hz -> field after a dry publish: the next scene was already
     * scheduled captured, so the first field scene is kept. */
    sim_init(&t, true);
    for (uint32_t v = 1u; v <= 4u; ++v) {
        (void)sim_publish(&t, v, false, false, 0u, false, 1u);
    }
    expect(t.skipped == 1u && !t.pending_skip, "transition set after the dry publish");
    expect(!sim_publish(&t, 6u, false, false, 0u, false, 1u), "field publish adds no cadence slot");
    expect(t.shown == 4u && t.skipped == 1u, "first field scene after dry publish is kept");
    expect(!sim_publish(&t, 8u, false, false, 0u, false, 1u), "field keeps subsequent publishes");

    /* 60 Hz -> field after a captured publish: a dry slot was already
     * scheduled for the next scene, so the first field scene can be skipped
     * (documented transition limitation); the field publish itself adds no
     * new skip and the next field scene is captured. */
    sim_init(&t, true);
    for (uint32_t v = 1u; v <= 3u; ++v) {
        (void)sim_publish(&t, v, false, false, 0u, false, 1u);
    }
    expect(t.shown == 3u && t.pending_skip,
           "transition set after captured publish has pending dry slot");
    (void)sim_publish(&t, 5u, false, false, 0u, false, 1u);
    expect(t.skipped == 1u && !t.pending_skip,
           "first field scene skipped only by the prior 60 Hz slot");
    (void)sim_publish(&t, 7u, false, false, 0u, false, 1u);
    expect(t.shown == 4u && t.skipped == 1u, "following field scene is kept");
}

static void test_fallback(void) {
    sim s;

    sim_init(&s, true);
    for (uint32_t v = 1u; v <= 12u; ++v) {
        expect(!sim_publish(&s, v, true, false, 0u, false, 1u),
               "fallback publish never establishes cadence");
    }
    expect(s.shown == 12u && s.skipped == 0u, "fallback publishes never gain a cadence skip");
    expect(!s.pending_skip, "fallback schedules no dry scene");

    /* A normal publish after fallback starts the cadence observation again. */
    sim_init(&s, true);
    (void)sim_publish(&s, 1u, true, false, 0u, false, 1u);
    expect(!sim_publish(&s, 2u, false, false, 0u, false, 1u),
           "first normal interval after fallback is not enough");
    expect(sim_publish(&s, 3u, false, false, 0u, false, 1u),
           "second normal interval establishes after fallback");
}

static void test_scripts_lag_fast(void) {
    sim s;

    /* A scripted run exercises the normal picture cadence: the dry slot still
     * applies, and never twice in a row. */
    sim_init(&s, true);
    for (uint32_t v = 1u; v <= 20u; ++v) {
        (void)sim_publish(&s, v, false, false, 0u, true, 1u);
    }
    expect(s.shown == 11u && s.skipped == 9u, "script active still exercises normal 30 Hz cadence");
    expect(s.max_consecutive_skips == 1u, "script cadence never skips two pictures in a row");

    expect(!kj_capture_skip_picture_cadence(false, 2u, false, true, 1u, false),
           "script still suppresses the behind skip");
    expect(kj_capture_skip_picture_cadence(false, 2u, false, false, 1u, false),
           "behind skip unchanged without script");
    expect(!kj_capture_skip_picture_cadence(false, 2u, true, false, 1u, false),
           "behind never skips twice");
    expect(kj_capture_skip_picture_cadence(false, 0u, false, false, 3u, false),
           "fast-forward skip unchanged");
    expect(!kj_capture_skip_picture_cadence(false, 0u, false, false, 2u, false),
           "2x does not auto-skip");
    expect(!kj_capture_skip_picture_cadence(false, 0u, true, false, 3u, false),
           "fast-forward never skips twice");
    expect(kj_capture_skip_picture_cadence(false, 0u, false, true, 3u, false),
           "fast-forward keeps its script behaviour");
    expect(!kj_capture_skip_picture_cadence(false, 0u, true, false, 1u, true),
           "cadence respects skipped_last");
    expect(kj_capture_skip_picture_cadence(false, 0u, false, false, 1u, true),
           "cadence slot skips a clean publish");
    expect(!kj_capture_skip_picture_cadence(true, 0u, false, false, 1u, true),
           "capture beats cadence");
}

/* Model the one-skip decision over both cadence and lag: no two skipped
 * publishes in a row may be produced by any combination. */
static void test_no_consecutive_skips(void) {
    sim s;

    sim_init(&s, true);
    for (uint32_t v = 1u; v <= 40u; ++v) {
        const uint32_t behind = (v % 7u < 2u) ? 2u : 0u;
        (void)sim_publish(&s, v, false, false, behind, false, 1u);
    }
    expect(s.max_consecutive_skips <= 1u, "lag and cadence never skip twice in a row");
    expect(s.shown > 0u && s.skipped > 0u, "lag/cadence mix exercises both paths");
    expect(s.shown + s.skipped == 40u, "every publish accounted for");
}

int main(void) {
    test_default_off();
    test_cadence_60hz();
    test_pending_captures();
    test_field_transitions();
    test_fallback();
    test_scripts_lag_fast();
    test_no_consecutive_skips();
    puts("PASS picture_cadence: 30 Hz cadence, transitions, captures, scripts, lag/fast, off");
    return EXIT_SUCCESS;
}
