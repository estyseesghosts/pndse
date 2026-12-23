#ifndef KJ_APP_CHEATS_H
#define KJ_APP_CHEATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KJ_CHEATS_MAX 32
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

/* Reads `folder`/cheats.txt once during startup and starts what it turns on:
 * the script `folder`/NAME.lua, or else the built-in switch NAME. Without the
 * file all are off. `game` names the edition for scripts, and `seed` starts
 * their random numbers. */
void kj_cheats_load(const char *folder, const char *game, uint32_t seed);

/* The number of the built-in switch called `name`, or -1. */
int kj_cheats_find_switch(const char *name);
void kj_cheats_set_switch(int index, bool on);

#endif
