/*
 * nitro_port_cheats.h: the cheat switches the patched games ask about.
 *
 * The player turns them on in sdmc:/3ds/<port>/cheats/cheats.txt, read once at
 * startup by src/app/cheats.c. All are off without that file, and the game
 * then behaves as it always did. A switch changes the answer the game gets,
 * never a stored option, so the save is the same with it on or off.
 */

#ifndef NITRO_PORT_CHEATS_H_
#define NITRO_PORT_CHEATS_H_

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NITRO_PORT_CHEAT_FAST_TEXT,          /* messages print a page at a time */
    NITRO_PORT_CHEAT_FAST_HP_BARS,       /* HP and Exp. bars move faster */
    NITRO_PORT_CHEAT_NO_LOW_HP_BEEP,     /* no alarm at low HP */
    NITRO_PORT_CHEAT_ALWAYS_RUN,         /* run without B; B walks */
    NITRO_PORT_CHEAT_WALK_THROUGH_WALLS, /* nothing blocks a step on foot */
    NITRO_PORT_CHEAT_HM_WITHOUT_MOVE,    /* an owned HM works untaught */
    NITRO_PORT_CHEAT_FAST_HEAL,          /* short Pokemon Center animation */
    NITRO_PORT_CHEAT_SET_MODE,           /* no free switch after a knockout */
    NITRO_PORT_CHEAT_TYPE_HINTS,         /* effectiveness on the move buttons */
    NITRO_PORT_CHEAT_COUNT,
} NitroPortCheat;

/* Returns 1 when the player has turned `cheat` on, otherwise 0. */
int NitroPort_Cheat(NitroPortCheat cheat);

#ifdef __cplusplus
}
#endif

#endif
