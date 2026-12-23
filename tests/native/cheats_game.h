/* The pretend game's state, for tests to set and check. */
#ifndef CHEATS_GAME_H
#define CHEATS_GAME_H

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stdbool.h>

extern char game_log[16384];
extern NitroPortCheatMon game_party[6];
extern int game_party_count;
extern int game_balls;
extern int game_badges;
extern int game_repels[3]; /* Super Repel, Max Repel, Repel */
extern int game_added, game_money, game_steps, game_heals;

/* Whether the log has a line with `text`. */
bool game_logged(const char *text);

#endif
