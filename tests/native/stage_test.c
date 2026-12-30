/* Leaving-character stage: host test for src/runtime/kj_stage.c.
 * Build: cc -I src -I src/runtime -I src/compat/nitro/include \
 *        tests/native/stage_test.c src/runtime/kj_stage.c \
 *        src/runtime/kj_field_view.c -o stage_test */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kj_bridge.h"
#include "kj_field_view.h"
#include "nitro_port_stage.h"

static int s_logs;
static char s_last_log[160];

extern void NitroPort_Log(const char *fmt, ...);

void NitroPort_Log(const char *fmt, ...) {
    if (strncmp(fmt, "[stage]", 7) == 0) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(s_last_log, sizeof(s_last_log), fmt, args);
        va_end(args);
        ++s_logs;
    }
}

static void use_view(uint32_t mode, uint32_t screen) {
    kj_field_view_configure(mode, mode);
    kj_field_view_set_scene(screen, 1);
}

static int step_actor(const void *actor, NitroPortStageBox *box, unsigned int blocked,
                      int *direction) {
    const int result = NitroPort_StageNext(actor, box, 1, blocked, direction);
    if (result == NITRO_PORT_STAGE_WALK) {
        switch (*direction) {
        case NITRO_PORT_STAGE_UP: {
            box->y0 -= 16;
            box->y1 -= 16;
            break;
        }
        case NITRO_PORT_STAGE_DOWN: {
            box->y0 += 16;
            box->y1 += 16;
            break;
        }
        case NITRO_PORT_STAGE_LEFT: {
            box->x0 -= 16;
            box->x1 -= 16;
            break;
        }
        case NITRO_PORT_STAGE_RIGHT: {
            box->x0 += 16;
            box->x1 += 16;
            break;
        }
        default: {
            assert(0);
            break;
        }
        }
    }
    return result;
}

static int walks_until_removed(const void *actor, NitroPortStageBox *box, int first_dir,
                               int *last_dir) {
    int walks = 0;
    int dir = first_dir;
    while (1) {
        const int result = step_actor(actor, box, 0u, &dir);
        assert(result == NITRO_PORT_STAGE_WALK || result == NITRO_PORT_STAGE_REMOVE);
        if (result == NITRO_PORT_STAGE_REMOVE) {
            *last_dir = dir;
            return walks;
        }
        ++walks;
    }
}

static void test_enter_and_logs(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();

    NitroPortStageBox outside = {256, 80, 272, 96};
    assert(NitroPort_StageEnter(&outside) == 1);
    assert(strcmp(s_last_log, "[stage] appears at 256..272 80..96") == 0);
    const int first_logs = s_logs;

    NitroPortStageBox inside = {100, 80, 116, 96};
    assert(NitroPort_StageEnter(&inside) == 0);
    NitroPortStageBox invisible = {400, 80, 416, 96};
    assert(NitroPort_StageEnter(&invisible) == 0);
    assert(NitroPort_StageEnter(NULL) == 0);
    assert(s_logs == first_logs);

    use_view(KJ_FIELD_VIEW_2X, KJ_SCREEN_FIELD);
    assert(NitroPort_StageEnter(&outside) == 0);
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
}

static void test_2x_never_keeps(void) {
    use_view(KJ_FIELD_VIEW_2X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 1;
    int dir = -1;

    NitroPortStageBox cases[4] = {
        {40, 80, 56, 96},
        {40, 20, 56, 36},
        {0, 80, 16, 96},
        {240, 80, 256, 96},
    };
    for (int i = 0; i < 4; ++i) {
        assert(NitroPort_StageLeave(&actor, &cases[i], NITRO_PORT_STAGE_RIGHT) == 0);
        assert(NitroPort_StageIsLeaving(&actor) == 0);
    }
    assert(NitroPort_StageNext(&actor, &cases[0], 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
}

static void test_four_sides(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();

    int left_actor = 1;
    NitroPortStageBox left = {-48, 80, -32, 96};
    assert(NitroPort_StageLeave(&left_actor, &left, NITRO_PORT_STAGE_LEFT) == 1);
    assert(NitroPort_StageIsLeaving(&left_actor) == 1);
    int dir = -1;
    int walks = walks_until_removed(&left_actor, &left, -1, &dir);
    assert(walks == 3 && dir == NITRO_PORT_STAGE_LEFT);
    assert(NitroPort_StageIsLeaving(&left_actor) == 0);

    int right_actor = 2;
    NitroPortStageBox right = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&right_actor, &right, NITRO_PORT_STAGE_RIGHT) == 1);
    walks = walks_until_removed(&right_actor, &right, -1, &dir);
    assert(walks == 5 && dir == NITRO_PORT_STAGE_RIGHT);
    assert(NitroPort_StageIsLeaving(&right_actor) == 0);

    int up_actor = 3;
    NitroPortStageBox up = {100, -16, 116, 0};
    assert(NitroPort_StageLeave(&up_actor, &up, NITRO_PORT_STAGE_UP) == 1);
    walks = walks_until_removed(&up_actor, &up, -1, &dir);
    assert(walks == 2 && dir == NITRO_PORT_STAGE_UP);
    assert(NitroPort_StageIsLeaving(&up_actor) == 0);

    int down_actor = 4;
    NitroPortStageBox down = {100, 192, 116, 208};
    assert(NitroPort_StageLeave(&down_actor, &down, NITRO_PORT_STAGE_DOWN) == 1);
    walks = walks_until_removed(&down_actor, &down, -1, &dir);
    assert(walks == 2 && dir == NITRO_PORT_STAGE_DOWN);
    assert(NitroPort_StageIsLeaving(&down_actor) == 0);
}

static void test_rejections(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 10;

    /* Partly inside the DS area: never keep. */
    NitroPortStageBox partial[4] = {
        {248, 80, 264, 96},
        {-8, 80, 8, 96},
        {100, 184, 116, 200},
        {100, -8, 116, 8},
    };
    for (int i = 0; i < 4; ++i) {
        assert(NitroPort_StageLeave(&actor, &partial[i], NITRO_PORT_STAGE_RIGHT) == 0);
    }

    /* Wholly outside the visible area: never keep. */
    NitroPortStageBox gone[4] = {
        {-120, 80, -104, 96},
        {400, 80, 416, 96},
        {100, -120, 116, -104},
        {100, 300, 116, 316},
    };
    for (int i = 0; i < 4; ++i) {
        assert(NitroPort_StageLeave(&actor, &gone[i], NITRO_PORT_STAGE_LEFT) == 0);
    }
    assert(NitroPort_StageIsLeaving(&actor) == 0);
}

static void test_wait_and_corners(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 20;
    int dir = -1;

    NitroPortStageBox box = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_WAIT);
    assert(NitroPort_StageNext(&actor, &box, 1, 0u, &dir) == NITRO_PORT_STAGE_WALK);
    assert(dir == NITRO_PORT_STAGE_RIGHT);
    NitroPort_StageForget(&actor);

    /* Top-right corner: RIGHT blocked, so take the other outward way, UP. */
    NitroPortStageBox corner = {264, -16, 280, 0};
    assert(NitroPort_StageLeave(&actor, &corner, NITRO_PORT_STAGE_RIGHT) == 1);
    assert(NitroPort_StageNext(&actor, &corner, 1, 1u << NITRO_PORT_STAGE_RIGHT, &dir) ==
           NITRO_PORT_STAGE_WALK);
    assert(dir == NITRO_PORT_STAGE_UP);
    corner.y0 -= 16;
    corner.y1 -= 16;
    assert(NitroPort_StageNext(&actor, &corner, 1, 0u, &dir) == NITRO_PORT_STAGE_WALK);
    assert(dir == NITRO_PORT_STAGE_UP);
    corner.y0 -= 16;
    corner.y1 -= 16;
    assert(NitroPort_StageNext(&actor, &corner, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);

    /* Same corner with UP blocked: choose RIGHT instead, even though UP is nearer. */
    NitroPortStageBox corner2 = {264, -16, 280, 0};
    assert(NitroPort_StageLeave(&actor, &corner2, NITRO_PORT_STAGE_UP) == 1);
    assert(NitroPort_StageNext(&actor, &corner2, 1, 1u << NITRO_PORT_STAGE_UP, &dir) ==
           NITRO_PORT_STAGE_WALK);
    assert(dir == NITRO_PORT_STAGE_RIGHT);
    NitroPort_StageForget(&actor);

    /* Blocked with no other outward way: remove at once and free the entry. */
    NitroPortStageBox trapped = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&actor, &trapped, NITRO_PORT_STAGE_RIGHT) == 1);
    assert(NitroPort_StageNext(&actor, &trapped, 1, 1u << NITRO_PORT_STAGE_RIGHT, &dir) ==
           NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);
}

static void test_limits(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 30;
    int dir = -1;

    /* The box never moves: at most 12 steps, then REMOVE. */
    NitroPortStageBox box = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    int walks = 0;
    int result;
    for (int i = 0; i < 12; ++i) {
        result = NitroPort_StageNext(&actor, &box, 1, 0u, &dir);
        assert(result == NITRO_PORT_STAGE_WALK);
        assert(dir == NITRO_PORT_STAGE_RIGHT);
        ++walks;
    }
    assert(walks == 12);
    assert(NitroPort_StageNext(&actor, &box, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);

    /* Ready never arrives: at most 600 calls, then REMOVE. */
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    for (int i = 0; i < 599; ++i) {
        assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_WAIT);
    }
    assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);
}

static void test_capacity_duplicate_forget_clear(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    NitroPortStageBox box = {256, 80, 272, 96};

    int actors[NITRO_PORT_STAGE_MAX + 1];
    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        actors[i] = 100 + i;
        assert(NitroPort_StageLeave(&actors[i], &box, NITRO_PORT_STAGE_RIGHT) == 1);
    }
    int extra = 999;
    assert(NitroPort_StageLeave(&extra, &box, NITRO_PORT_STAGE_RIGHT) == 0);
    assert(NitroPort_StageIsLeaving(&extra) == 0);

    /* The same actor twice returns 1 without taking a second entry. */
    assert(NitroPort_StageLeave(&actors[0], &box, NITRO_PORT_STAGE_RIGHT) == 1);
    assert(NitroPort_StageLeave(&extra, &box, NITRO_PORT_STAGE_RIGHT) == 0);
    assert(NitroPort_StageIsLeaving(&actors[0]) == 1);

    NitroPort_StageForget(&actors[0]);
    assert(NitroPort_StageIsLeaving(&actors[0]) == 0);
    assert(NitroPort_StageLeave(&extra, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    int dir = -1;
    assert(NitroPort_StageNext(&actors[0], &box, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);

    NitroPort_StageForget(NULL);
    NitroPort_StageForget(&extra);
    NitroPort_StageClear();
    for (int i = 1; i < NITRO_PORT_STAGE_MAX; ++i) {
        assert(NitroPort_StageIsLeaving(&actors[i]) == 0);
    }
    assert(NitroPort_StageNext(&actors[1], &box, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageLeave(&actors[0], &box, NITRO_PORT_STAGE_RIGHT) == 1);
    NitroPort_StageClear();
}

static void test_view_change(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 400;
    int dir = -1;
    NitroPortStageBox box = {256, 80, 272, 96};

    /* Changing to 2x ends any leave immediately. */
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    use_view(KJ_FIELD_VIEW_2X, KJ_SCREEN_FIELD);
    assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);

    /* Leaving the field ends it too. */
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    kj_field_view_set_scene(KJ_SCREEN_BAG, 2);
    assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);

    /* Switching between 1x and legacy field also changes the view. */
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    assert(NitroPort_StageLeave(&actor, &box, NITRO_PORT_STAGE_RIGHT) == 1);
    use_view(KJ_FIELD_VIEW_LEGACY, KJ_SCREEN_FIELD);
    assert(NitroPort_StageNext(&actor, &box, 0, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
}

static void test_legacy_and_nulls(void) {
    use_view(KJ_FIELD_VIEW_LEGACY, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    int actor = 500;
    int dir = -1;

    /* Legacy shows 32 pixels past each DS side: the same rule applies. */
    NitroPortStageBox right = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&actor, &right, NITRO_PORT_STAGE_RIGHT) == 1);
    int walks = walks_until_removed(&actor, &right, -1, &dir);
    assert(walks == 2 && dir == NITRO_PORT_STAGE_RIGHT);

    NitroPortStageBox left = {-20, 80, -4, 96};
    assert(NitroPort_StageLeave(&actor, &left, NITRO_PORT_STAGE_LEFT) == 1);
    walks = walks_until_removed(&actor, &left, -1, &dir);
    assert(walks == 2 && dir == NITRO_PORT_STAGE_LEFT);

    NitroPortStageBox invisible = {288, 80, 304, 96};
    assert(NitroPort_StageLeave(&actor, &invisible, NITRO_PORT_STAGE_RIGHT) == 0);

    assert(NitroPort_StageLeave(NULL, &right, NITRO_PORT_STAGE_RIGHT) == 0);
    assert(NitroPort_StageLeave(&actor, NULL, NITRO_PORT_STAGE_RIGHT) == 0);
    assert(NitroPort_StageIsLeaving(NULL) == 0);
    assert(NitroPort_StageNext(NULL, &right, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageNext(&actor, NULL, 1, 0u, &dir) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&actor) == 0);
    int dir_actor = 501;
    NitroPortStageBox fresh = {256, 80, 272, 96};
    assert(NitroPort_StageLeave(&dir_actor, &fresh, NITRO_PORT_STAGE_RIGHT) == 1);
    assert(NitroPort_StageNext(&dir_actor, &right, 1, 0u, NULL) == NITRO_PORT_STAGE_REMOVE);
    assert(NitroPort_StageIsLeaving(&dir_actor) == 0);
    NitroPort_StageClear();
}

static void test_log_cap(void) {
    use_view(KJ_FIELD_VIEW_1X, KJ_SCREEN_FIELD);
    NitroPort_StageClear();
    const int before = s_logs;
    NitroPortStageBox box = {256, 80, 272, 96};
    for (int i = 0; i < 100; ++i) {
        assert(NitroPort_StageEnter(&box) == 1);
    }
    assert(s_logs <= 32);
    assert(s_logs == (before < 32 ? 32 : before));
}

int main(void) {
    test_enter_and_logs();
    test_2x_never_keeps();
    test_four_sides();
    test_rejections();
    test_wait_and_corners();
    test_limits();
    test_capacity_duplicate_forget_clear();
    test_view_change();
    test_legacy_and_nulls();
    test_log_cap();
    puts("stage_test: PASS");
    return 0;
}
