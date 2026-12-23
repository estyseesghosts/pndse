/* A pretend game for the native tests of the cheats: what the games' own code
 * answers on the console. */
#include "cheats_game.h"
#include "compat/nitro/include/nitro_port_menu.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

char game_log[16384];

void kj_log(const char *fmt, ...) {
    const size_t used = strlen(game_log);
    va_list args;
    va_start(args, fmt);
    vsnprintf(game_log + used, sizeof(game_log) - used, fmt, args);
    va_end(args);
}

bool game_logged(const char *text) {
    return strstr(game_log, text) != NULL;
}

NitroPortCheatMon game_party[6];
int game_party_count;
int game_balls;
int game_badges;
int game_repels[3]; /* Super Repel, Max Repel, Repel */

int NitroPort_GamePartyCount(void) {
    return game_party_count;
}

int NitroPort_GamePartyMon(int slot, NitroPortCheatMon *mon) {
    assert(slot >= 0 && slot < game_party_count);
    *mon = game_party[slot];
    return 1;
}

int NitroPort_GameBoxMon(int slot) {
    assert(slot >= 0 && slot < game_party_count);
    if (!NitroPort_CheatInWarp() || game_party_count == 1) {
        return 0;
    }
    --game_party_count;
    memmove(&game_party[slot], &game_party[slot + 1],
            (size_t)(game_party_count - slot) * sizeof(game_party[0]));
    return 1;
}

int NitroPort_GameItemCount(int item) {
    switch (item) {
    case 17:
        return 3;
    case 76:
        return game_repels[0];
    case 77:
        return game_repels[1];
    case 79:
        return game_repels[2];
    default:
        return 0;
    }
}

int game_added, game_money, game_steps, game_heals;

int NitroPort_GameAddItem(int item, int count) {
    if (item == 1) {
        return 0;
    }
    game_added += count;
    return 1;
}

int NitroPort_GameMoney(void) {
    return game_money;
}

void NitroPort_GameAddMoney(int amount) {
    game_money += amount;
}

void NitroPort_GameHealParty(void) {
    ++game_heals;
}

int NitroPort_GameRepelSteps(void) {
    return game_steps;
}

void NitroPort_GameSetRepelSteps(int steps) {
    game_steps = steps;
}

void NitroPort_GameAskRepel(void *field_system, int item) {
    (void)field_system;
    (void)item;
}

void NitroPort_GameMonName(int slot, unsigned short *out, int size) {
    char name[8];
    snprintf(name, sizeof(name), "Mon%d", slot);
    NitroPort_EncodeText(name, out, size);
}

void NitroPort_GameAreaName(int area, unsigned short *out, int size) {
    char name[16];
    snprintf(name, sizeof(name), "Area%d", area);
    NitroPort_EncodeText(name, out, size);
}

int NitroPort_GameHasBall(void) {
    return game_balls;
}

int NitroPort_GameBadges(void) {
    return game_badges;
}

int NitroPort_GameFirstStage(int species) {
    return species == 404 || species == 405 ? 403 : species;
}
