/*
 * nitro_port_cheats.h: what the patched games ask cheats about.
 *
 * The player turns cheats on in sdmc:/3ds/<port>/cheats/cheats.txt, read once
 * at startup by src/app/cheats.c. All are off without that file, and the game
 * then behaves as it always did.
 *
 * Switches are plain on/off answers, cheap enough to ask every frame. Events
 * run Lua, so the game must raise them at most a few times per step or battle
 * action. A cheat changes the answer the game gets, never a stored option.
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

/*
 * The events, each with its values in order. "=" marks the ones a script may
 * change. src/cheats/events.c gives their names in Lua and their ranges.
 */
typedef enum {
    NITRO_PORT_EVENT_REPEL_CHECK,   /* active= */
    NITRO_PORT_EVENT_REPEL_END,     /* none */
    NITRO_PORT_EVENT_WILD_PICK,     /* species=, level=, area, method */
    NITRO_PORT_EVENT_WILD_MADE,     /* species, level, shiny=, nature= */
    NITRO_PORT_EVENT_WILD_BATTLE,   /* area, species, level, shiny, catchable */
    NITRO_PORT_EVENT_TRAINER_PARTY, /* trainer, slot, count, species=, level= */
    NITRO_PORT_EVENT_EXP,           /* slot, level, fought, full, amount= */
    NITRO_PORT_EVENT_FAINTED,       /* side, slot, species */
    NITRO_PORT_EVENT_BATTLE_ITEM,   /* item, refuse= */
    NITRO_PORT_EVENT_BALL_TRY,      /* item, species, shiny, refuse= */
    NITRO_PORT_EVENT_CATCH_ROLL,    /* item, species, shiny, shakes= */
    NITRO_PORT_EVENT_NICKNAME,      /* species, required= */
    NITRO_PORT_EVENT_BATTLE_END,    /* result, wild */
    NITRO_PORT_EVENT_ITEM_SPEND,    /* item, count, teaching, keep= */
    NITRO_PORT_EVENT_LEVEL_UP,      /* slot, species, level, allow= */
    NITRO_PORT_EVENT_GIFT,          /* species=, level=, egg */
    NITRO_PORT_EVENT_MAP_ENTER,     /* map, area */
    NITRO_PORT_EVENT_BLACKOUT,      /* none */
    NITRO_PORT_EVENT_COUNT,
} NitroPortCheatEvent;

/* Returns 1 when a script listens to `event`. Ask this before working out
 * values that cost something. */
int NitroPort_CheatListens(NitroPortCheatEvent event);

/* Raises `event` with its `count` values and writes the answers back into them.
 * Every answer has been checked against its range. A script that fails leaves
 * them alone. Returns 1 when a value changed. Game thread only. */
int NitroPort_CheatEvent(NitroPortCheatEvent event, int *values, int count);

#ifdef __cplusplus
}
#endif

#endif
