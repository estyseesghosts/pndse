/*
 * ask_data.c: more of the games' side of the events, for what ask.c does not
 * cover: the games' own tables, new Pokemon, items and the world.
 */

#include "compat/nitro/include/nitro_port_cheats.h"
#include "compat/nitro/include/nitro_port_menu.h"
#include "diagnostics/log.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(values) ((int)(sizeof(values) / sizeof((values)[0])))
#define NATURES 25
#define STATS 6

/* ----------------------------------------------------------- new Pokemon */

int NitroPort_AskEvolution(int species, int level, int held, int item, int into) {
    int values[] = {species, level, held, item, into};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_EVOLUTION, values, COUNT(values));
    return values[4];
}

void NitroPort_AskLearnMove(int species, int form, int *level, int *move) {
    int values[] = {species, form, *level, *move};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_LEARN_MOVE, values, COUNT(values));
    *level = values[2];
    *move = values[3];
}

int NitroPort_AskTm(int species, int form, int number, int hm, int can) {
    int values[] = {species, form, number, hm != 0, can != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_TM_CHECK, values, COUNT(values));
    return values[4];
}

int NitroPort_AskPokemonMade(NitroPortNewMon *mon) {
    enum { IV = 3, NATURE = IV + STATS, SHINY, SECOND_ABILITY, VALUES };
    int values[VALUES] = {mon->origin, mon->species, mon->level};
    const uint32_t old = mon->personality;

    memcpy(&values[IV], mon->iv, sizeof(mon->iv));
    values[NATURE] = (int)(old % NATURES);
    values[SHINY] = NitroPort_IsShiny(mon->trainer_id, old);
    values[SECOND_ABILITY] = (int)(old & 1);
    const int nature = values[NATURE], shiny = values[SHINY];
    if (!NitroPort_CheatEvent(NITRO_PORT_EVENT_POKEMON_MADE, values, VALUES)) {
        return 0;
    }
    memcpy(mon->iv, &values[IV], sizeof(mon->iv));
    if (values[NATURE] != nature || values[SHINY] != shiny ||
        values[SECOND_ABILITY] != (int)(old & 1)) {
        mon->personality =
            NitroPort_FindPersonality(mon->trainer_id, old, values[SHINY], mon->gender_ratio,
                                      values[NATURE], values[SECOND_ABILITY]);
    }
    return 1;
}

int NitroPort_AskMoveset(int origin, int trainer, int species, int level, int moves[4], int *item) {
    enum { MOVES = 4 };
    int values[] = {origin, trainer, species, level, moves[0], moves[1], moves[2], moves[3], *item};
    const int old_item = *item;
    int compact[MOVES] = {0};
    int count = 0;

    if (!NitroPort_CheatEvent(NITRO_PORT_EVENT_MOVESET, values, COUNT(values))) {
        return 0;
    }
    for (int i = 0; i < MOVES; ++i) {
        const int move = values[4 + i];
        int seen = move == 0;
        for (int j = 0; j < count; ++j) {
            seen |= compact[j] == move;
        }
        if (!seen) {
            compact[count++] = move;
        }
    }
    if (count == 0) {
        /* Nobody goes without a move: keep the game's first one, still compact. */
        for (int i = 0; i < MOVES; ++i) {
            if (moves[i] != 0) {
                compact[count++] = moves[i];
                break;
            }
        }
    }
    int changed = *item != old_item;
    for (int i = 0; i < MOVES; ++i) {
        changed |= moves[i] != (i < count ? compact[i] : 0);
    }
    if (changed) {
        for (int i = 0; i < MOVES; ++i) {
            moves[i] = i < count ? compact[i] : 0;
        }
        *item = values[8];
    }
    return changed;
}

/* ----------------------------------------------------------------- items */

void NitroPort_AskItemFound(int place, int hidden, int *item, int *count) {
    int values[] = {place, hidden != 0, *item, *count};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ITEM_FOUND, values, COUNT(values));
    *item = values[2];
    *count = values[3];
}

void NitroPort_AskItemGiven(int place, int *item, int *count) {
    int values[] = {place, *item, *count};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ITEM_GIVEN, values, COUNT(values));
    *item = values[1];
    *count = values[2];
}

int NitroPort_AskHeldItem(int species, int level, int item) {
    int values[] = {species, level, item};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_HELD_ITEM, values, COUNT(values));
    return values[2];
}

/* ---------------------------------------------------------------- battle */

int NitroPort_AskEffectChance(int side, int target, int move, int chance) {
    int values[] = {side, target, move, chance};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_EFFECT_CHANCE, values, COUNT(values));
    return values[3];
}

int NitroPort_AskStatusRefused(int side, int target, int move, int status, int already) {
    int values[] = {side, target, move, status, already, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_STATUS, values, COUNT(values));
    return values[5];
}

enum {
    ELEMENTS = 18,       /* slots for the 17 types (events.c ELEMENT_MAX) plus ??? */
    ELEMENT_MYSTERY = 9, /* the ??? type, which nothing is weak to */
    CHART_MARKER = 0xFE,
    CHART_END = 0xFF,
    NEUTRAL = 10,
    /* The games' chart is a terminated list; never walk past the output
     * buffer's row capacity looking for its end. */
    CHART_INPUT_ROWS = NITRO_PORT_CHART_ROWS,
};

static unsigned char s_chart[NITRO_PORT_CHART_ROWS][3];

/* The games' messages know these four factors and no others. */
static int nearest_factor(int percent) {
    return percent < 25 ? 0 : percent < 75 ? 5 : percent < 150 ? NEUTRAL : 20;
}

static int add_row(int row, int attack, int defend, int factor) {
    s_chart[row][0] = (unsigned char)attack;
    s_chart[row][1] = (unsigned char)defend;
    s_chart[row][2] = (unsigned char)factor;
    return row + 1;
}

const unsigned char (*NitroPort_AskTypeChart(const unsigned char (*from)[3]))[3] {
    uint8_t factors[ELEMENTS][ELEMENTS];
    uint8_t late[ELEMENTS][ELEMENTS] = {{0}}; /* rows Foresight takes away */
    int is_late = 0, changed = 0, row = 0;

    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_TYPE_MATCHUP)) {
        return from;
    }
    memset(factors, NEUTRAL, sizeof(factors));
    int ended = 0;
    for (int i = 0; i < CHART_INPUT_ROWS; ++i) {
        if (from[i][0] == CHART_END) {
            ended = 1;
            break;
        }
        if (from[i][0] == CHART_MARKER) {
            is_late = 1;
        } else if (from[i][0] < ELEMENTS && from[i][1] < ELEMENTS) {
            factors[from[i][0]][from[i][1]] = from[i][2];
            late[from[i][0]][from[i][1]] = (uint8_t)is_late;
        } else {
            /* Both indices address factors and late; a bad row cannot be used. */
            kj_log("[cheats] type chart row %d out of range: %u %u", i, from[i][0], from[i][1]);
            return from;
        }
    }
    if (!ended) {
        kj_log("[cheats] type chart has no end mark in %d rows", CHART_INPUT_ROWS);
        return from;
    }
    for (int attack = 0; attack < ELEMENTS; ++attack) {
        for (int defend = 0; defend < ELEMENTS; ++defend) {
            if (attack == ELEMENT_MYSTERY || defend == ELEMENT_MYSTERY) {
                continue;
            }
            int values[] = {attack, defend, factors[attack][defend] * 10};
            if (NitroPort_CheatEvent(NITRO_PORT_EVENT_TYPE_MATCHUP, values, COUNT(values))) {
                factors[attack][defend] = (uint8_t)nearest_factor(values[2]);
                changed = 1;
            }
        }
    }
    if (!changed) {
        return from;
    }
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < ELEMENTS * ELEMENTS; ++i) {
            const int attack = i / ELEMENTS, defend = i % ELEMENTS;
            const int factor = factors[attack][defend];
            /* Foresight only takes away what does nothing. */
            const int goes_late = late[attack][defend] != 0 && factor == 0;
            if (factor != NEUTRAL && goes_late == pass) {
                row = add_row(row, attack, defend, factor);
            }
        }
        row = add_row(row, pass == 0 ? CHART_MARKER : CHART_END,
                      pass == 0 ? CHART_MARKER : CHART_END, 0);
    }
    return (const unsigned char(*)[3])s_chart;
}

_Static_assert(ELEMENTS *ELEMENTS + 2 <= NITRO_PORT_CHART_ROWS, "every pair may need a row");

/* -------------------------------------------------------------- trainers */

void NitroPort_TellSwitchIn(int side, int slot, int species, int level, int hp) {
    int values[] = {side, slot + 1, species, level, hp};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_SWITCH_IN, values, COUNT(values));
}

unsigned int NitroPort_AskTrainerAi(int trainer, int side, unsigned int flags) {
    int values[] = {trainer, side, (flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_TRAINER_AI, values, COUNT(values));
    return (flags & ~7u) | (unsigned)(values[2] | values[3] << 1 | values[4] << 2);
}

int NitroPort_AskTrainerItem(int trainer, int slot, int item) {
    int values[] = {trainer, slot + 1, item};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_TRAINER_ITEM, values, COUNT(values));
    return values[2];
}

int NitroPort_AskTrainerSees(int trainer, int beaten, int battle) {
    int values[] = {trainer, beaten != 0, battle != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_TRAINER_SEES, values, COUNT(values));
    return values[2];
}

/* ------------------------------------------------------------- the world */

/* The DS key register's bits, held down or not. */
enum { KEY_B = 1 << 1, KEY_SELECT = 1 << 2, KEY_R = 1 << 8, KEY_L = 1 << 9 };

int NitroPort_TellKeys(unsigned int pressed, unsigned int held) {
    const int menu = NitroPort_Cheat(NITRO_PORT_CHEAT_MENU);
    int button;

    if (pressed & KEY_L) {
        button = NITRO_PORT_BUTTON_L;
    } else if (pressed & KEY_R) {
        button = NITRO_PORT_BUTTON_R;
    } else if ((pressed & KEY_SELECT) && !menu) {
        button = NITRO_PORT_BUTTON_SELECT;
    } else {
        return 0;
    }
    int values[] = {button, (held & KEY_B) != 0};
    const int heard = NitroPort_CheatListens(NITRO_PORT_EVENT_HOTKEY);
    NitroPort_CheatEvent(NITRO_PORT_EVENT_HOTKEY, values, COUNT(values));
    return heard;
}

int NitroPort_AskWeather(int map, int weather) {
    int values[] = {map, weather};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_WEATHER, values, COUNT(values));
    return values[1];
}

int NitroPort_AskBadge(int badge, int has) {
    int values[] = {badge, has != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BADGE_CHECK, values, COUNT(values));
    return values[1];
}

int NitroPort_AskCoinsWon(int amount) {
    int values[] = {amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_COINS_WON, values, COUNT(values));
    return values[0];
}

int NitroPort_AskBerryGrowth(void) {
    int values[] = {100};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BERRY_GROWTH, values, COUNT(values));
    return values[0];
}

int NitroPort_AskSafariBalls(int balls) {
    int values[] = {balls};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_SAFARI_BALLS, values, COUNT(values));
    return values[0];
}

int NitroPort_AskRoamerHere(int species) {
    int values[] = {species, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ROAMER, values, COUNT(values));
    return values[1];
}

int NitroPort_AskSwarm(int choices, int choice) {
    int values[] = {choices, choice + 1};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_SWARM, values, COUNT(values));
    return values[1] <= choices ? values[1] - 1 : choice;
}

int NitroPort_AskStarter(int slot, int species) {
    int values[] = {slot + 1, species};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_STARTER, values, COUNT(values));
    return values[1];
}
