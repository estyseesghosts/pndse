/*
 * stage_api_test.c: host tests for NitroPort's actor-staging API.
 *
 * Compiled with the production kj_stage.c and kj_field_view.c. The API is
 * inert by default: no pndse caller invokes it, so all state starts empty.
 */
#include "compat/nitro/include/nitro_port_stage.h"
#include "runtime/kj_field_view.h"
#include "runtime/kj_bridge.h"

#include <assert.h>
#include <stdio.h>

void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

static char s_actors[16];
static char s_a, s_b, s_c;

static void wide_field(void) {
    kj_field_view_reset();
    kj_field_view_configure(KJ_FIELD_VIEW_1X, KJ_FIELD_VIEW_1X);
    kj_field_view_set_scene(KJ_SCREEN_FIELD, 1u);
    const kj_field_view_desc *v = kj_field_view_current();
    assert(v->upper_field && v->effective_mode == KJ_FIELD_VIEW_1X);
    assert(v->vis_x0 < 0.0f && v->vis_x1 > 256.0f);
}

static void narrow_field(void) {
    kj_field_view_reset();
    kj_field_view_configure(KJ_FIELD_VIEW_2X, KJ_FIELD_VIEW_2X);
    kj_field_view_set_scene(KJ_SCREEN_FIELD, 1u);
}

static void test_inert_by_default(void) {
    kj_field_view_reset();
    NitroPort_StageClear();
    assert(!NitroPort_StageIsLeaving(&s_a));
    int dir = -1;
    assert(NitroPort_StageNext(&s_a, NULL, 1, 0, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageLeave(&s_a, &(NitroPortStageBox){-40, 80, -20, 100},
                                NITRO_PORT_STAGE_LEFT) == 0);
    assert(NitroPort_StageEnter(&(NitroPortStageBox){-40, 80, -20, 100}) == 0);
    puts("PASS staging: inert by default and outside the field");
}

static void test_wide_visibility(void) {
    wide_field();
    NitroPort_StageClear();
    /* Inside DS: never kept. */
    assert(NitroPort_StageLeave(&s_a, &(NitroPortStageBox){10, 80, 30, 100},
                                NITRO_PORT_STAGE_LEFT) == 0);
    /* Beyond the visible edge: not visible either. */
    assert(NitroPort_StageLeave(&s_a, &(NitroPortStageBox){-200, 80, -180, 100},
                                NITRO_PORT_STAGE_LEFT) == 0);
    assert(NitroPort_StageEnter(&(NitroPortStageBox){-200, 80, -180, 100}) == 0);
    /* Outside DS, inside visible side band: appears and can be staged. */
    const NitroPortStageBox side = {-40, 80, -20, 100};
    assert(NitroPort_StageEnter(&side) == 1);
    assert(NitroPort_StageLeave(&s_a, &side, NITRO_PORT_STAGE_LEFT) == 1);
    assert(NitroPort_StageIsLeaving(&s_a));
    assert(NitroPort_StageLeave(&s_a, &side, NITRO_PORT_STAGE_LEFT) == 1);
    assert(!NitroPort_StageIsLeaving(&s_b));
    NitroPort_StageForget(&s_a);
    assert(!NitroPort_StageIsLeaving(&s_a));
    puts("PASS staging: visible side band, duplicate leave and forget");
}

static void test_walk_and_bounds(void) {
    wide_field();
    NitroPort_StageClear();
    const NitroPortStageBox side = {-40, 80, -20, 100};
    assert(NitroPort_StageLeave(&s_a, &side, NITRO_PORT_STAGE_LEFT) == 1);
    int dir = -1;
    assert(NitroPort_StageNext(&s_a, &side, 0, 0, &dir) == NITRO_PORT_STAGE_WAIT);
    assert(NitroPort_StageNext(&s_a, &side, 1, 0, &dir) == NITRO_PORT_STAGE_WALK);
    assert(dir == NITRO_PORT_STAGE_LEFT);
    /* With its only exit blocked it has no way out and is removed. */
    assert(NitroPort_StageNext(&s_a, &side, 1, 0xFu, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(!NitroPort_StageIsLeaving(&s_a));

    /* Bounded steps: a still-visible actor never stays for ever. */
    const NitroPortStageBox band = {260, 80, 280, 100};
    assert(NitroPort_StageLeave(&s_b, &band, NITRO_PORT_STAGE_RIGHT) == 1);
    unsigned steps = 0;
    while (NitroPort_StageNext(&s_b, &band, 1, 0, &dir) == NITRO_PORT_STAGE_WALK) {
        ++steps;
        assert(steps <= 12u);
    }
    assert(steps == 12u);
    assert(!NitroPort_StageIsLeaving(&s_b));
    puts("PASS staging: walk direction, blocked exits and bounded steps");
}

static void test_capacity_and_scene_change(void) {
    wide_field();
    NitroPort_StageClear();
    const NitroPortStageBox side = {-40, 80, -20, 100};
    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        assert(NitroPort_StageLeave(&s_actors[i], &side, NITRO_PORT_STAGE_LEFT) == 1);
    }
    char extra = 0;
    assert(NitroPort_StageLeave(&extra, &side, NITRO_PORT_STAGE_LEFT) == 0);
    NitroPort_StageClear();
    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        assert(!NitroPort_StageIsLeaving(&s_actors[i]));
    }

    /* 2x never stages; a view change drops an existing entry. */
    narrow_field();
    assert(NitroPort_StageLeave(&s_c, &side, NITRO_PORT_STAGE_LEFT) == 0);
    assert(NitroPort_StageEnter(&side) == 0);
    wide_field();
    assert(NitroPort_StageLeave(&s_c, &side, NITRO_PORT_STAGE_LEFT) == 1);
    narrow_field();
    int dir = -1;
    assert(NitroPort_StageNext(&s_c, &side, 1, 0, &dir) == NITRO_PORT_STAGE_REMOVE);
    puts("PASS staging: capacity, clear, 2x exclusion and view change");
}

int main(void) {
    test_inert_by_default();
    test_wide_visibility();
    test_walk_and_bounds();
    test_capacity_and_scene_change();
    puts("PASS NitroPort staging: all cases");
    return 0;
}
