/*
 * nitro_port_menu.h: the port's own menu, opened with SELECT in the field.
 *
 * The engine decides what the rows say and what a button does. The games draw
 * the rows in their own window and letters, and open their own screens for
 * naming, moves and the PC. Nothing is allocated while the menu is closed.
 */

#ifndef NITRO_PORT_MENU_H_
#define NITRO_PORT_MENU_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NITRO_PORT_MENU_ROWS 7
#define NITRO_PORT_MENU_TEXT 32 /* letters in a row's text, with the end mark */

/* What a game does after a button. */
enum {
    NITRO_PORT_MENU_STAY,
    NITRO_PORT_MENU_REDRAW,
    NITRO_PORT_MENU_CLOSE,
    /* Leave the field for one of the game's screens, then show the menu again.
     * All but BOXES are about the Pokemon in NitroPort_MenuSlot. */
    NITRO_PORT_MENU_RENAME,
    NITRO_PORT_MENU_RELEARN,
    NITRO_PORT_MENU_FORGET,
    NITRO_PORT_MENU_BOXES,
    /* Close, then use the item in NitroPort_MenuItem as if it were registered. */
    NITRO_PORT_MENU_USE_ITEM,
    /* Another save is in place. End the program without saving. */
    NITRO_PORT_MENU_QUIT,
};

enum {
    NITRO_PORT_MENU_KEY_UP,
    NITRO_PORT_MENU_KEY_DOWN,
    NITRO_PORT_MENU_KEY_LEFT,
    NITRO_PORT_MENU_KEY_RIGHT,
    NITRO_PORT_MENU_KEY_A,
    NITRO_PORT_MENU_KEY_B,
};

/* Both in the games' letter codes. */
typedef struct {
    unsigned short left[NITRO_PORT_MENU_TEXT];
    unsigned short right[NITRO_PORT_MENU_TEXT];
    int selected;
} NitroPortMenuRow;

/* Returns 0 when the player has not turned the menu on, or there is no memory.
 * After 1, MenuClose must follow. */
int NitroPort_MenuOpen(void);
/* 1 from a successful MenuOpen until MenuClose, 0 otherwise. */
int NitroPort_MenuIsOpen(void);
void NitroPort_MenuTitle(unsigned short out[NITRO_PORT_MENU_TEXT]);
/* Returns 0 for a row below the last one. */
int NitroPort_MenuRow(int row, NitroPortMenuRow *out);
int NitroPort_MenuPress(int key);
/* The party slot the last action is about, from 0. */
int NitroPort_MenuSlot(void);
/* The item to use. Ask before MenuClose. */
int NitroPort_MenuItem(void);
/* One of the game's screens has closed. `move` is the move the player picked
 * to forget, 0 to 3, or -1. */
void NitroPort_MenuReturned(int move);
/* Saves changed cheats to cheats.txt and starts or stops them. Returns 0 when
 * the write failed, 1 otherwise. */
int NitroPort_MenuClose(void);

/*
 * What the menu asks the games, in src/game of each port. Slots count from 0.
 */

/* Opens the menu when the player stands still and has it turned on. Returns 1
 * when it did. */
int NitroPort_GameOpenMenu(void *field_system);

/* The nickname, in the game's letters. */
void NitroPort_GameMonName(int slot, unsigned short *out, int size);

typedef struct {
    int iv[6], ev[6]; /* in the order of `stat` in scripts */
    int nature;
    int ability;      /* the one it has */
    int abilities[2]; /* the ones its species can have, 0 for no second */
    int can_relearn;  /* there are moves to relearn */
    int can_forget;   /* it knows more than one move */
} NitroPortMonDetails;

/* Returns 0 for an Egg or a damaged Pokemon. */
int NitroPort_GameMonDetails(int slot, NitroPortMonDetails *out);
/* Gives it another nature and one of its species' two Abilities, `which` 0 or
 * 1. It keeps its gender and whether it is shiny. */
void NitroPort_GameSetMonNature(int slot, int nature, int which);
/* The name of one of its moves, in the game's letters. */
void NitroPort_GameMonMoveName(int slot, int move, unsigned short *out, int size);
void NitroPort_GameForgetMove(int slot, int move);
/* Whether the PC boxes may be opened from here. */
int NitroPort_GameBoxesAllowed(void);
/* The items in the bag that could be registered, from 0. Returns 0 after the
 * last one. */
int NitroPort_GameUsableItem(int index);

/*
 * Copies of the save, in `backups` beside it, newest first. Count reads the
 * folder, and the others are about what it found.
 */
int NitroPort_BackupMake(void); /* 0 when it failed */
int NitroPort_BackupCount(void);
void NitroPort_BackupName(int index, char *out, int size); /* 2026-12-23 19:15 */
int NitroPort_BackupIsAutomatic(int index);
/* Backs up the save that is there now and puts the copy in its place. After a 1
 * the game must end without saving. */
int NitroPort_BackupPutBack(int index);

/*
 * Replaces the personality in a Pokemon as the games keep it in the party, all
 * 236 bytes, and scrambles its data again to match. The caller must then set
 * its Ability and work out its stats. `size_bytes` is the size of the caller's
 * struct and must be at least NITRO_PORT_MON_BYTES; smaller structs are left
 * untouched. Only the first NITRO_PORT_MON_BYTES are ever read or written.
 */
#define NITRO_PORT_MON_BYTES 236
void NitroPort_ChangePersonalityBytes(void *mon, unsigned int personality, size_t size_bytes);
/* Default argument in C: the 2-argument form keeps the 236-byte contract. */
#define NITRO_PORT_CHANGE_PERSONALITY_ARG3_(_1, _2, _3, NAME, ...) NAME
#define NITRO_PORT_CHANGE_PERSONALITY_DEFAULT(mon, personality)                                    \
    NitroPort_ChangePersonalityBytes((mon), (personality), NITRO_PORT_MON_BYTES)
#define NITRO_PORT_CHANGE_PERSONALITY_SIZED(mon, personality, bytes)                               \
    NitroPort_ChangePersonalityBytes((mon), (personality), (bytes))
#define NitroPort_ChangePersonality(...)                                                           \
    NITRO_PORT_CHANGE_PERSONALITY_ARG3_(__VA_ARGS__, NITRO_PORT_CHANGE_PERSONALITY_SIZED,          \
                                        NITRO_PORT_CHANGE_PERSONALITY_DEFAULT, _)                  \
    (__VA_ARGS__)
/* A personality of this nature and Ability, 0 or 1, shiny or not, that gives
 * the same gender as `old`. `gender_ratio` is the species' own. Changes as
 * little of `old` as it can, and returns `old` when there is none. */
unsigned int NitroPort_FindPersonality(unsigned int trainer_id, unsigned int old, int shiny,
                                       int gender_ratio, int nature, int which_ability);
int NitroPort_IsShiny(unsigned int trainer_id, unsigned int personality);

#ifdef __cplusplus
}
#endif

#endif
