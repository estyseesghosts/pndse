/*
 * ask_kept.c: events the games would ask about all the time. Scripts are asked
 * once and the answer is kept until the scripts start again.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(values) ((int)(sizeof(values) / sizeof((values)[0])))

/* Whether an entry was asked about, and whether that changed it. */
typedef enum { NOT_ASKED, UNCHANGED, CHANGED } answer_state;

/* ----------------------------------------------------------- record tables */

/* Gen IV offsets and sizes: kohjoh patch 2020:981,991,1091,1118,1153,1160 and
 * sinjoh patch 0024:665,675,876,925,934, against MoveTbl (move.h:6-22, 0x10)
 * and BASE_STATS (pokemon_types_def.h:9-42, 0x2C). Gen V: unowa's
 * kj_ask_kept_unowa.c:24-30,104-106,201-211 against WazaData (0x24) and
 * PersonalData (0x3C), confirmed by docs/data/layout-probe.md:143.
 *
 * Gen IV learnsets pack (level << 9) | move in one halfword ending 0xFFFF.
 * Gen V learnsets hold (move, level) halfword pairs ending 0xFFFF/0xFFFF.
 * Only the tables and their bounds live here; port-specific conversions
 * (accuracy markers, damage-kind mapping, form tables) stay in the ports. */
enum {
    MOVE_VALUES = 6,
    SPECIES_VALUES = 11,
    MOVE_END = 0xFFFF,
    MOVE_BITS = 9,
    MOVE_MASK = (1 << MOVE_BITS) - 1,
};

static const uint8_t k_move_gen4[MOVE_VALUES] = {3, 5, 4, 6, 7, 2};
static const uint8_t k_move_gen5[MOVE_VALUES] = {3, 4, 0, 5, 10, 2};
static const uint8_t k_species_gen4[SPECIES_VALUES] = {0, 1, 2, 3, 4, 5, 6, 7, 0x16, 0x17, 8};
static const uint8_t k_species_gen5[SPECIES_VALUES] = {0, 1, 2, 3, 4, 5, 6, 7, 0x18, 0x19, 8};

typedef struct {
    size_t move_bytes;
    const uint8_t *move_offsets;
    size_t species_bytes;
    const uint8_t *species_offsets;
    bool paired_learnset;
} cheat_records;

static const cheat_records k_records_gen4 = {
    NITRO_PORT_MOVE_BYTES_GEN4, k_move_gen4,
    NITRO_PORT_SPECIES_BYTES_GEN4, k_species_gen4, false,
};
static const cheat_records k_records_gen5 = {
    NITRO_PORT_MOVE_BYTES_GEN5, k_move_gen5,
    NITRO_PORT_SPECIES_BYTES_GEN5, k_species_gen5, true,
};

static const cheat_records *records_for(NitroPortCheatLayout layout) {
    switch (layout) {
    case NITRO_PORT_CHEAT_LAYOUT_GEN4:
        return &k_records_gen4;
    case NITRO_PORT_CHEAT_LAYOUT_GEN5:
        return &k_records_gen5;
    default:
        return NULL;
    }
}

/* -------------------------------------------------------------- the moves */

enum { MOVE_ENTRIES = 471 };

typedef struct {
    uint8_t state;  /* an answer_state */
    uint8_t layout; /* NitroPortCheatLayout the answer was asked for */
    uint8_t values[MOVE_VALUES];
} move_answer;

static move_answer *s_moves; /* MOVE_ENTRIES of them, once needed */

void NitroPort_EditMoveLayout(int move, void *record, size_t record_bytes,
                              NitroPortCheatLayout layout) {
    const cheat_records *const rec = records_for(layout);
    if (rec == NULL || record == NULL || record_bytes < rec->move_bytes) {
        return;
    }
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
    if (answer->state == NOT_ASKED || answer->layout != (uint8_t)layout) {
        int values[MOVE_VALUES + 1] = {move};
        for (int i = 0; i < MOVE_VALUES; ++i) {
            values[i + 1] = bytes[rec->move_offsets[i]];
        }
        const int changed = NitroPort_CheatEvent(NITRO_PORT_EVENT_MOVE_DATA, values, COUNT(values));
        answer->state = changed ? CHANGED : UNCHANGED;
        answer->layout = (uint8_t)layout;
        for (int i = 0; i < MOVE_VALUES; ++i) {
            answer->values[i] = (uint8_t)values[i + 1];
        }
    }
    for (int i = 0; answer->state == CHANGED && i < MOVE_VALUES; ++i) {
        bytes[rec->move_offsets[i]] = answer->values[i];
    }
}

void NitroPort_EditMovesLayout(void *records, int count, size_t record_bytes,
                               NitroPortCheatLayout layout) {
    const cheat_records *const rec = records_for(layout);
    if (rec == NULL || records == NULL || count <= 0 || record_bytes < rec->move_bytes) {
        return;
    }
    if ((size_t)count > SIZE_MAX / record_bytes) {
        return;
    }
    for (int i = 1; i < count && NitroPort_CheatListens(NITRO_PORT_EVENT_MOVE_DATA); ++i) {
        NitroPort_EditMoveLayout(i, (uint8_t *)records + (size_t)i * record_bytes, record_bytes,
                                 layout);
    }
}

/* ------------------------------------------------------------ the species */

enum { SPECIES_ENTRIES = 508, SPECIES_LAST = 493 };

/* What the scripts made of each entry so far. */
typedef struct {
    uint8_t state;  /* an answer_state */
    uint8_t layout; /* NitroPortCheatLayout the answer was asked for */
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

void NitroPort_EditSpeciesLayout(int entry, void *record, size_t record_bytes,
                                 NitroPortCheatLayout layout) {
    const cheat_records *const rec = records_for(layout);
    if (rec == NULL || record == NULL || record_bytes < rec->species_bytes) {
        return;
    }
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
    if (answer->state == NOT_ASKED || answer->layout != (uint8_t)layout) {
        int values[SPECIES_VALUES + 2];
        species_of_entry(entry, &values[0], &values[1]);
        for (int i = 0; i < SPECIES_VALUES; ++i) {
            values[i + 2] = bytes[rec->species_offsets[i]];
        }
        const int changed =
            NitroPort_CheatEvent(NITRO_PORT_EVENT_SPECIES_DATA, values, COUNT(values));
        answer->state = changed ? CHANGED : UNCHANGED;
        answer->layout = (uint8_t)layout;
        for (int i = 0; i < SPECIES_VALUES; ++i) {
            answer->values[i] = (uint8_t)values[i + 2];
        }
    }
    for (int i = 0; answer->state == CHANGED && i < SPECIES_VALUES; ++i) {
        bytes[rec->species_offsets[i]] = answer->values[i];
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

void NitroPort_EditLearnsetLayout(int species, int form, unsigned short *list,
                                  size_t list_bytes, NitroPortCheatLayout layout) {
    const cheat_records *const rec = records_for(layout);
    if (rec == NULL || list == NULL || list_bytes % sizeof(*list) != 0) {
        return;
    }
    if (rec->paired_learnset && list_bytes != NITRO_PORT_LEARNSET_UNBOUNDED &&
        list_bytes % (2 * sizeof(*list)) != 0) {
        return; /* a Gen V pair must have its level halfword */
    }
    if (!NitroPort_CheatListens(NITRO_PORT_EVENT_LEARN_MOVE)) {
        return;
    }
    const size_t halfwords = list_bytes / sizeof(*list);
    const bool bounded = list_bytes != NITRO_PORT_LEARNSET_UNBOUNDED;

    if (!rec->paired_learnset) {
        for (size_t i = 0; (!bounded || i < halfwords) && list[i] != MOVE_END; ++i) {
            int level = list[i] >> MOVE_BITS;
            int move = list[i] & MOVE_MASK;
            NitroPort_AskLearnMove(species, form, &level, &move);
            list[i] = (unsigned short)(level << MOVE_BITS | move);
        }
        return;
    }
    if (!bounded) {
        for (; list[0] != MOVE_END || list[1] != MOVE_END; list += 2) {
            int level = list[1];
            int move = list[0];
            NitroPort_AskLearnMove(species, form, &level, &move);
            list[0] = (unsigned short)move;
            list[1] = (unsigned short)level;
        }
        return;
    }
    for (size_t i = 0; i + 1 < halfwords; i += 2) {
        if (list[i] == MOVE_END && list[i + 1] == MOVE_END) {
            break;
        }
        int level = list[i + 1];
        int move = list[i];
        NitroPort_AskLearnMove(species, form, &level, &move);
        list[i] = (unsigned short)move;
        list[i + 1] = (unsigned short)level;
    }
}

void NitroPort_CheatForget(void) {
    free(s_moves);
    free(s_species);
    s_moves = NULL;
    s_species = NULL;
    s_hour_asked = -1;
}
