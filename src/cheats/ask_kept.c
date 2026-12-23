/*
 * ask_kept.c: events the games would ask about all the time. Scripts are asked
 * once and the answer is kept until the scripts start again.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(values) ((int)(sizeof(values) / sizeof((values)[0])))

/* Whether an entry was asked about, and whether that changed it. */
typedef enum { NOT_ASKED, UNCHANGED, CHANGED } answer_state;

/* -------------------------------------------------------------- the moves */

enum { MOVE_ENTRIES = 471, MOVE_VALUES = 6 };

/* Both games keep a move in 16 bytes, these among them. */
static const uint8_t k_move_bytes[MOVE_VALUES] = {
    3, /* power */
    5, /* accuracy */
    4, /* type */
    6, /* PP */
    7, /* chance of the side effect */
    2, /* physical, special or status */
};
enum { MOVE_RECORD_BYTES = 16 };

typedef struct {
    uint8_t state; /* an answer_state */
    uint8_t values[MOVE_VALUES];
} move_answer;

static move_answer *s_moves; /* MOVE_ENTRIES of them, once needed */

void NitroPort_EditMove(int move, void *record) {
    uint8_t *const bytes = record;

    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_MOVE_DATA) || move <= 0 || move >= MOVE_ENTRIES) {
        return;
    }
    if (s_moves == NULL) {
        s_moves = calloc(MOVE_ENTRIES, sizeof(*s_moves));
        if (s_moves == NULL) {
            return;
        }
    }
    move_answer *const answer = &s_moves[move];
    if (answer->state == NOT_ASKED) {
        int values[MOVE_VALUES + 1] = {move};
        for (int i = 0; i < MOVE_VALUES; ++i) {
            values[i + 1] = bytes[k_move_bytes[i]];
        }
        const int changed = NitroPort_CheatEvent(NITRO_PORT_EVENT_MOVE_DATA, values, COUNT(values));
        answer->state = changed ? CHANGED : UNCHANGED;
        for (int i = 0; i < MOVE_VALUES; ++i) {
            answer->values[i] = (uint8_t)values[i + 1];
        }
    }
    for (int i = 0; answer->state == CHANGED && i < MOVE_VALUES; ++i) {
        bytes[k_move_bytes[i]] = answer->values[i];
    }
}

void NitroPort_EditMoves(void *records, int count) {
    for (int i = 1; i < count && NitroPort_CheatListens(NITRO_PORT_EVENT_MOVE_DATA); ++i) {
        NitroPort_EditMove(i, (uint8_t *)records + (size_t)i * MOVE_RECORD_BYTES);
    }
}

/* ------------------------------------------------------------ the species */

enum { SPECIES_ENTRIES = 508, SPECIES_LAST = 493, SPECIES_VALUES = 11 };

/* Where the values are in the record, which is the same in both games: six
 * stats, two types, two Abilities, the catch rate. */
static const uint8_t k_species_bytes[SPECIES_VALUES] = {0, 1, 2, 3, 4, 5, 6, 7, 0x16, 0x17, 8};

/* What the scripts made of each entry so far. */
typedef struct {
    uint8_t state; /* an answer_state */
    uint8_t values[SPECIES_VALUES];
} species_answer;

static species_answer *s_species; /* SPECIES_ENTRIES of them, once needed */

/* The species and form of an entry past the last species. */
static void species_of_entry(int entry, int *species, int *form) {
    static const struct {
        short first, species;
    } k_forms[] = {{503, 479}, {502, 492}, {501, 487}, {499, 413}, {496, 386}};

    *species = entry;
    *form = 0;
    for (int i = 0; entry > SPECIES_LAST && i < COUNT(k_forms); ++i) {
        if (entry >= k_forms[i].first) {
            *species = k_forms[i].species;
            *form = entry - k_forms[i].first + 1;
            break;
        }
    }
}

void NitroPort_EditSpecies(int entry, void *record) {
    uint8_t *const bytes = record;

    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_SPECIES_DATA) || entry <= 0 ||
        entry >= SPECIES_ENTRIES || entry == SPECIES_LAST + 1 || entry == SPECIES_LAST + 2) {
        return; /* the two after the last species are Eggs */
    }
    if (s_species == NULL) {
        s_species = calloc(SPECIES_ENTRIES, sizeof(*s_species));
        if (s_species == NULL) {
            return;
        }
    }
    species_answer *const answer = &s_species[entry];
    if (answer->state == NOT_ASKED) {
        int values[SPECIES_VALUES + 2];
        species_of_entry(entry, &values[0], &values[1]);
        for (int i = 0; i < SPECIES_VALUES; ++i) {
            values[i + 2] = bytes[k_species_bytes[i]];
        }
        const int changed =
            NitroPort_CheatEvent(NITRO_PORT_EVENT_SPECIES_DATA, values, COUNT(values));
        answer->state = changed ? CHANGED : UNCHANGED;
        for (int i = 0; i < SPECIES_VALUES; ++i) {
            answer->values[i] = (uint8_t)values[i + 2];
        }
    }
    for (int i = 0; answer->state == CHANGED && i < SPECIES_VALUES; ++i) {
        bytes[k_species_bytes[i]] = answer->values[i];
    }
}

/* --------------------------------------------------------------- the hour */

/* The hour last asked about, and the answer. */
static int s_hour_asked = -1, s_hour;

int NitroPort_AskHour(int hour) {
    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_HOUR)) {
        return hour;
    }
    if (hour != s_hour_asked) {
        int values[] = {hour};
        NitroPort_CheatEvent(NITRO_PORT_EVENT_HOUR, values, COUNT(values));
        s_hour_asked = hour;
        s_hour = values[0];
    }
    return s_hour;
}

/* ----------------------------------------------------------------- lists */

void NitroPort_EditLearnset(int species, int form, unsigned short *list) {
    enum { MOVE_BITS = 9, MOVE_MASK = (1 << MOVE_BITS) - 1, LIST_END = 0xFFFF };

    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_LEARN_MOVE)) {
        return;
    }
    for (; *list != LIST_END; ++list) {
        int level = *list >> MOVE_BITS;
        int move = *list & MOVE_MASK;
        NitroPort_AskLearnMove(species, form, &level, &move);
        *list = (unsigned short)(level << MOVE_BITS | move);
    }
}

void NitroPort_CheatForget(void) {
    free(s_moves);
    free(s_species);
    s_moves = NULL;
    s_species = NULL;
    s_hour_asked = -1;
}
