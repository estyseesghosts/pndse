/* Minimal legacy field-view description for the differential G3 harnesses.
 * Production code uses src/runtime/kj_field_view.c; these stubs only keep the
 * harnesses independent of the SD script parser while preserving the exact
 * legacy visibility constants. */
#include "diagnostics/perf.h"
#include "runtime/kj_field_view.h"

static kj_field_view_desc s_stub_view = {
    KJ_FIELD_VIEW_LEGACY, /* requested */
    KJ_FIELD_VIEW_LEGACY, /* configured */
    KJ_FIELD_VIEW_LEGACY, /* effective */
    0u,                   /* scene_id */
    0u,                   /* scene generation */
    1u,                   /* view generation */
    false,                /* upper_field */
    400.0f,
    240.0f, /* surface */
    1.25f,
    40.0f,
    0.0f, /* scale/offset */
    -32.0f,
    0.0f,
    288.0f,
    192.0f, /* visible DS bounds */
    1.25f,
    1.0f, /* clip half-extents */
};

const kj_field_view_desc *kj_field_view_current(void) {
    return &s_stub_view;
}

void kj_field_view_set_vis_cull_enabled(bool enabled) {
    s_stub_view.scene_generation = enabled ? 0u : 1u;
}

bool kj_field_view_vis_cull_enabled(void) {
    return true;
}

void kj_field_view_set_box_cull_enabled(bool enabled) {
    (void)enabled;
}

bool kj_field_view_box_cull_enabled(void) {
    return true;
}

/* kj_g3.c accumulates logic-phase capture time through the perf stages.
 * The differential harnesses link it without perf.c, so provide inert
 * stubs here. Weak, so a harness that does link perf.c keeps the real
 * implementations. Guarded like perf.h: with HGSS_PROFILE_OFF the
 * kj_perf_* names are macros and kj_g3.c does not reference them. */
#ifndef HGSS_PROFILE_OFF
__attribute__((weak)) uint64_t kj_perf_now(void) {
    static uint64_t ticks;

    return ++ticks;
}

__attribute__((weak)) void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks) {
    (void)stage;
    (void)ticks;
}

__attribute__((weak)) bool kj_perf_capture_sampled(void) {
    return true;
}
#endif

/* For fixtures that never log; the others define their own. */
__attribute__((weak)) void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}
