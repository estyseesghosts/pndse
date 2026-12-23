#ifndef KJ_APP_CHEATS_H
#define KJ_APP_CHEATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KJ_CHEATS_MAX 96
#define KJ_CHEAT_NAME_MAX 31

/* What cheats.txt asks for, each name once and in the order of the file. */
typedef struct {
    struct {
        char name[KJ_CHEAT_NAME_MAX + 1]; /* lower case */
        bool on;
    } cheats[KJ_CHEATS_MAX];
    int count;
    unsigned rejected; /* lines that were logged and ignored */
} kj_cheats_list;

/* Pure parser, usable by native tests. The last valid line for a cheat wins.
 * Names are letters, digits and underscores, since they become file names.
 * `name.setting = value` lines belong to the cheat's script and are skipped. */
void kj_cheats_parse(const char *text, size_t length, kj_cheats_list *list);

/* Turns `name` on or off in the text of a cheats.txt: in the last line for it,
 * or in a new line at the end. Comments and settings stay. Returns a new block
 * the caller frees, NULL without memory. */
char *kj_cheats_edit(const char *text, size_t length, const char *name, bool on,
                     size_t *new_length);

/* Everything the menu can turn on: the file's cheats in its order, then the
 * switches and scripts the file does not mention. False when nothing was
 * loaded yet. */
bool kj_cheats_list_all(kj_cheats_list *list);

/* Writes `changes` to cheats.txt and starts the cheats again, with what
 * the scripts have kept so far. When the file can't be written nothing
 * changes and the result is false. */
bool kj_cheats_change(const kj_cheats_list *changes);

/* Reads `folder`/cheats.txt during startup and starts what it turns on:
 * the script `folder`/NAME.lua, or else the built-in switch NAME. Without the
 * file all are off. `game` names the edition for scripts, and `seed` starts
 * their random numbers. */
void kj_cheats_load(const char *folder, const char *game, uint32_t seed);

/* The number of the built-in switch called `name`, or -1. */
int kj_cheats_find_switch(const char *name);
void kj_cheats_set_switch(int index, bool on);

#endif
