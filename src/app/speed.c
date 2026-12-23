/*
 * speed.c: which speed the game runs at, from the buttons and the cheats
 * fast_forward and skip_scenes.
 */

#include "app/speed.h"

#include "diagnostics/log.h"
#include "compat/nitro/include/nitro_port_cheats.h"

enum { DS_B = 0x0002, DS_R = 0x0100, DS_L = 0x0200, DS_BOTH = DS_L | DS_R };

#define FASTEST 4u
/* A scene says so once a frame of the game, which is two V-blanks. */
#define SCENE_VBLANKS 4u

static unsigned s_chosen = 1;
static bool s_both_down, s_b_down;
static unsigned s_scene_left;
static unsigned s_count;

uint16_t kj_speed_buttons(uint16_t keys) {
    const bool both = (keys & DS_BOTH) == DS_BOTH;

    s_b_down = (keys & DS_B) != 0;
    s_scene_left -= s_scene_left > 0;
    if (!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_FORWARD)) {
        s_chosen = 1;
        s_both_down = false;
        return keys;
    }
    if (both && !s_both_down) {
        s_chosen = s_chosen == FASTEST ? 1 : s_chosen * 2;
        kj_log("[speed] %ux", s_chosen);
    }
    /* Until both are up again, or letting go of one would press the other. */
    s_both_down = both || (s_both_down && (keys & DS_BOTH) != 0);
    return s_both_down ? (uint16_t)(keys & ~DS_BOTH) : keys;
}

void NitroPort_SceneRuns(void) {
    s_scene_left = SCENE_VBLANKS;
}

unsigned kj_speed_now(void) {
    if (s_scene_left > 0 && s_b_down && NitroPort_Cheat(NITRO_PORT_CHEAT_SKIP_SCENES)) {
        return FASTEST;
    }
    return s_chosen;
}

bool kj_speed_waits(void) {
    return ++s_count % kj_speed_now() == 0;
}
