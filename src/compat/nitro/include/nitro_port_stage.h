/*
 * nitro_port_stage.h: characters leaving a picture that is wider than a DS's.
 *
 * Field scripts walk a character off the DS screen and remove it there. At 1x
 * the player sees 72 pixels more on each side and 24 above and below, so the
 * character vanishes in plain sight. A game asks here before a script removes
 * one. If only the wider picture still shows it, the game keeps it, out of
 * reach of scripts and collisions, and lets it walk on until it is gone.
 *
 * Positions are where the character is drawn, in DS pixels: 0 to 255 across,
 * 0 to 191 down, and beyond that for what a DS would not have shown. At 2x and
 * outside the field nothing is ever kept, and the games behave as they did.
 */

#ifndef NITRO_PORT_STAGE_H_
#define NITRO_PORT_STAGE_H_

#ifdef __cplusplus
extern "C" {
#endif

/* The box a character is drawn in. x1 and y1 are just outside it. */
typedef struct {
    int x0, y0, x1, y1;
} NitroPortStageBox;

enum {
    NITRO_PORT_STAGE_UP,
    NITRO_PORT_STAGE_DOWN,
    NITRO_PORT_STAGE_LEFT,
    NITRO_PORT_STAGE_RIGHT,
};

enum {
    NITRO_PORT_STAGE_WAIT,   /* the current step is not over */
    NITRO_PORT_STAGE_WALK,   /* take a step in *direction */
    NITRO_PORT_STAGE_REMOVE, /* gone, or it has no way out: remove it now */
};

/* The most characters that can be leaving at once. */
#define NITRO_PORT_STAGE_MAX 8

/*
 * A script is about to remove `actor`, which last walked or faces `direction`.
 * Returns 1 to keep it: then call StageNext for it in every frame of the field
 * until that says REMOVE. Returns 0 to remove it at once, as the game does:
 * when any of it is where a DS would show it, when none of it is visible, or
 * when too many are leaving already.
 */
int NitroPort_StageLeave(const void *actor, const NitroPortStageBox *box, int direction);

/*
 * What a character that is leaving does next. `ready` is 1 when its last step
 * is over. `blocked` has bit 1 << direction set for each way it cannot go. It
 * keeps its direction if that leads out of the picture, and otherwise takes the
 * nearest edge. It never turns back towards the middle.
 */
int NitroPort_StageNext(const void *actor, const NitroPortStageBox *box, int ready,
                        unsigned int blocked, int *direction);

/* Whether `actor` is leaving. Scripts, collisions and saving must not see it. */
int NitroPort_StageIsLeaving(const void *actor);
/* The game removed `actor` itself, for example with its map. */
void NitroPort_StageForget(const void *actor);
/* The field ended or a map was loaded: forget them all. */
void NitroPort_StageClear(void);

/*
 * A script has just put a character at `box`. Returns 1 when the player sees it
 * appear where a DS would not have shown it. For now this only counts and logs
 * them, to learn which scenes need more.
 */
int NitroPort_StageEnter(const NitroPortStageBox *box);

#ifdef __cplusplus
}
#endif

#endif
