/* Regressions for version-tagged cheat record tables in ask_kept.c.
 *
 * Gen IV is the default so current ports are bit-identical; Gen V ports opt in
 * with explicit record sizes and NITRO_PORT_CHEAT_LAYOUT_GEN5. Every offset,
 * size and terminator here is cited in the header and in ask_kept.c.
 */

#include "cheats/events.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int s_events;

int NitroPort_CheatListens(NitroPortCheatEvent event) {
    return event == NITRO_PORT_EVENT_MOVE_DATA || event == NITRO_PORT_EVENT_SPECIES_DATA ||
           event == NITRO_PORT_EVENT_LEARN_MOVE;
}

int NitroPort_CheatEvent(NitroPortCheatEvent event, int *values, int count) {
    ++s_events;
    if (event == NITRO_PORT_EVENT_MOVE_DATA) {
        assert(count == 7);
        for (int i = 1; i < count; ++i) {
            values[i] = (values[i] + 3) & 0xFF;
        }
    } else if (event == NITRO_PORT_EVENT_SPECIES_DATA) {
        assert(count == 13);
        for (int i = 2; i < count; ++i) {
            values[i] = (values[i] + 5) & 0xFF;
        }
    } else {
        assert(false);
    }
    return 1;
}

void NitroPort_AskLearnMove(int species, int form, int *level, int *move) {
    (void)species;
    (void)form;
    ++s_events;
    *level += 1;
    *move += 7;
}

static void expect_bytes(const uint8_t *bytes, const uint8_t *expected, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (bytes[i] != expected[i]) {
            fprintf(stderr, "byte %zu: got %u, expected %u\n", i, bytes[i], expected[i]);
        }
    }
    assert(memcmp(bytes, expected, size) == 0);
}

static void test_gen4_default_moves(void) {
    uint8_t rec[16], expected[16];
    static const uint8_t offsets[6] = {3, 5, 4, 6, 7, 2};

    for (int i = 0; i < 16; ++i) {
        rec[i] = (uint8_t)(i + 1);
        expected[i] = rec[i];
    }
    for (int i = 0; i < 6; ++i) {
        expected[offsets[i]] = (uint8_t)((rec[offsets[i]] + 3) & 0xFF);
    }
    s_events = 0;
    NitroPort_EditMove(1, rec);
    assert(s_events == 1);
    expect_bytes(rec, expected, sizeof(rec));
    NitroPort_CheatForget();

    /* EditMoves keeps the 16-byte stride for arrays of Gen IV MoveTbl. */
    uint8_t table[3 * 16];
    for (int i = 0; i < (int)sizeof(table); ++i) {
        table[i] = (uint8_t)(i & 0xFF);
    }
    s_events = 0;
    NitroPort_EditMoves(table, 3);
    assert(s_events == 2); /* moves 1 and 2 */
    assert(table[16 + 3] == (uint8_t)((16 + 3 + 3) & 0xFF));
    assert(table[32 + 3] == (uint8_t)((32 + 3 + 3) & 0xFF));
    assert(table[16 + 0] == 16);
    NitroPort_CheatForget();
}

static void test_gen5_moves(void) {
    uint8_t rec[36], expected[36];
    static const uint8_t offsets[6] = {3, 4, 0, 5, 10, 2};

    for (int i = 0; i < 36; ++i) {
        rec[i] = (uint8_t)(i + 1);
        expected[i] = rec[i];
    }
    for (int i = 0; i < 6; ++i) {
        expected[offsets[i]] = (uint8_t)((rec[offsets[i]] + 3) & 0xFF);
    }
    s_events = 0;
    NitroPort_EditMove(1, rec, sizeof(rec), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 1);
    expect_bytes(rec, expected, sizeof(rec));
    /* Gen IV offsets that differ from Gen V kept their original values. */
    assert(rec[7] == 8 && rec[6] == 7);
    NitroPort_CheatForget();

    uint8_t table[3 * 36];
    for (int i = 0; i < (int)sizeof(table); ++i) {
        table[i] = (uint8_t)(i & 0xFF);
    }
    s_events = 0;
    NitroPort_EditMoves(table, 3, sizeof(rec), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 2);
    assert(table[36 + 0] == (uint8_t)((36 + 0 + 3) & 0xFF));
    assert(table[72 + 0] == (uint8_t)((72 + 0 + 3) & 0xFF));
    assert(table[36 + 7] == 43); /* Gen IV writes here, Gen V does not */
    assert(table[36 + 10] == (uint8_t)((36 + 10 + 3) & 0xFF));
    NitroPort_CheatForget();
}

static void test_species(void) {
    static const uint8_t offsets4[11] = {0, 1, 2, 3, 4, 5, 6, 7, 0x16, 0x17, 8};
    static const uint8_t offsets5[11] = {0, 1, 2, 3, 4, 5, 6, 7, 0x18, 0x19, 8};
    uint8_t gen4[44], expected4[44], gen5[60], expected5[60];

    for (int i = 0; i < 44; ++i) {
        gen4[i] = (uint8_t)(i + 1);
        expected4[i] = gen4[i];
    }
    for (int i = 0; i < 11; ++i) {
        expected4[offsets4[i]] = (uint8_t)((gen4[offsets4[i]] + 5) & 0xFF);
    }
    s_events = 0;
    NitroPort_EditSpecies(1, gen4);
    assert(s_events == 1);
    expect_bytes(gen4, expected4, sizeof(gen4));
    assert(gen4[0x18] == 0x19 && gen4[0x19] == 0x1A);
    NitroPort_CheatForget();

    for (int i = 0; i < 60; ++i) {
        gen5[i] = (uint8_t)(i + 1);
        expected5[i] = gen5[i];
    }
    for (int i = 0; i < 11; ++i) {
        expected5[offsets5[i]] = (uint8_t)((gen5[offsets5[i]] + 5) & 0xFF);
    }
    s_events = 0;
    NitroPort_EditSpecies(1, gen5, sizeof(gen5), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 1);
    expect_bytes(gen5, expected5, sizeof(gen5));
    assert(gen5[0x16] == 0x17 && gen5[0x17] == 0x18);
    NitroPort_CheatForget();
}

static void test_learnsets(void) {
    /* Gen IV: (level << 9) | move halfwords, ending at 0xFFFF. */
    unsigned short gen4[] = {(unsigned short)(2 << 9 | 33), (unsigned short)(8 << 9 | 467), 0xFFFF};
    s_events = 0;
    NitroPort_EditLearnset(1, 0, gen4);
    assert(s_events == 2);
    assert(gen4[0] == (3 << 9 | 40) && gen4[1] == (9 << 9 | 474) && gen4[2] == 0xFFFF);
    NitroPort_CheatForget();

    /* A bounded Gen IV list with no terminator must stop at list_bytes. */
    unsigned short packed[3] = {(unsigned short)(2 << 9 | 33), (unsigned short)(3 << 9 | 34),
                                (unsigned short)(4 << 9 | 35)};
    s_events = 0;
    NitroPort_EditLearnset(1, 0, packed, sizeof(packed), NITRO_PORT_CHEAT_LAYOUT_GEN4);
    assert(s_events == 3);
    assert(packed[0] == (3 << 9 | 40) && packed[1] == (4 << 9 | 41) &&
           packed[2] == (5 << 9 | 42));
    NitroPort_CheatForget();

    /* Gen V: (move, level) halfword pairs, ending at 0xFFFF/0xFFFF. */
    unsigned short gen5[] = {33, 2, 560, 8, 0xFFFF, 0xFFFF};
    s_events = 0;
    NitroPort_EditLearnset(1, 0, gen5, sizeof(gen5), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 2);
    assert(gen5[0] == 40 && gen5[1] == 3 && gen5[2] == 567 && gen5[3] == 9 &&
           gen5[4] == 0xFFFF && gen5[5] == 0xFFFF);
    NitroPort_CheatForget();

    unsigned short pairs[4] = {33, 2, 560, 8};
    s_events = 0;
    NitroPort_EditLearnset(1, 0, pairs, sizeof(pairs), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 2);
    assert(pairs[0] == 40 && pairs[1] == 3 && pairs[2] == 567 && pairs[3] == 9);
    NitroPort_CheatForget();
}

static void test_refusals(void) {
    uint8_t move[36], species[60], before[60];
    for (int i = 0; i < 60; ++i) {
        species[i] = (uint8_t)(i + 1);
    }
    memcpy(move, species, sizeof(move));
    memcpy(before, species, sizeof(before));

    s_events = 0;
    NitroPort_EditMove(1, move, 35, NITRO_PORT_CHEAT_LAYOUT_GEN5);
    NitroPort_EditMove(1, move, 15, NITRO_PORT_CHEAT_LAYOUT_GEN4);
    NitroPort_EditMove(1, move, 36, (NitroPortCheatLayout)99);
    NitroPort_EditMoves(move, 2, 35, NITRO_PORT_CHEAT_LAYOUT_GEN5);
    NitroPort_EditSpecies(1, species, 59, NITRO_PORT_CHEAT_LAYOUT_GEN5);
    NitroPort_EditSpecies(1, species, 43, NITRO_PORT_CHEAT_LAYOUT_GEN4);
    NitroPort_EditSpecies(1, species, 60, (NitroPortCheatLayout)99);
    assert(s_events == 0);
    expect_bytes(move, before, sizeof(move));
    expect_bytes(species, before, sizeof(species));

    unsigned short odd_bytes[4] = {33, 2, 560, 8};
    unsigned short odd_pairs[3] = {33, 2, 560};
    unsigned short copy[4];
    memcpy(copy, odd_bytes, sizeof(copy));
    s_events = 0;
    NitroPort_EditLearnset(1, 0, odd_bytes, 3, NITRO_PORT_CHEAT_LAYOUT_GEN4);
    NitroPort_EditLearnset(1, 0, odd_pairs, sizeof(odd_pairs), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    NitroPort_EditLearnset(1, 0, odd_bytes, sizeof(odd_bytes), (NitroPortCheatLayout)99);
    assert(s_events == 0);
    expect_bytes((const uint8_t *)odd_bytes, (const uint8_t *)copy, sizeof(copy));
    NitroPort_CheatForget();
}

static void test_layout_switch_reasks(void) {
    uint8_t gen4[16], gen5[36];
    memset(gen4, 0, sizeof(gen4));
    memset(gen5, 0, sizeof(gen5));

    /* The same move asked under Gen IV then Gen V must not apply Gen IV's
     * cached answers to Gen V offsets. */
    NitroPort_EditMove(1, gen4);
    s_events = 0;
    NitroPort_EditMove(1, gen5, sizeof(gen5), NITRO_PORT_CHEAT_LAYOUT_GEN5);
    assert(s_events == 1);
    assert(gen5[0] == 3 && gen5[3] == 3 && gen5[4] == 3 && gen5[5] == 3 &&
           gen5[10] == 3 && gen5[2] == 3);
    assert(gen5[7] == 0);
    NitroPort_CheatForget();
}

int main(void) {
    test_gen4_default_moves();
    test_gen5_moves();
    test_species();
    test_learnsets();
    test_refusals();
    test_layout_switch_reasks();
    return 0;
}
