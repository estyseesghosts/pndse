/*
 * personality.c: another personality for a Pokemon the player owns, for its
 * nature and Ability. Nature, Ability, gender and colour all come from that
 * one number, and it also decides how the games scramble a Pokemon's data.
 */

#include "compat/nitro/include/nitro_port_menu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NATURES 25u
#define SHINY_BELOW 8u

/* ------------------------------------------------------------- finding one */

int NitroPort_IsShiny(unsigned int trainer_id, unsigned int personality) {
    const uint32_t both = trainer_id ^ personality;
    return ((both >> 16) ^ (both & 0xFFFFu)) < SHINY_BELOW;
}

/* Species of one gender or none have a ratio of 0, 254 or 255. */
static bool same_gender(int ratio, uint32_t a, uint32_t b) {
    if (ratio <= 0 || ratio >= 254) {
        return true;
    }
    return ((a & 0xFFu) < (uint32_t)ratio) == ((b & 0xFFu) < (uint32_t)ratio);
}

/* The upper half that makes `low` shiny, `step` 0 to 7 for the eight there
 * are. */
static uint32_t shiny_with(uint32_t trainer_id, uint32_t low, uint32_t step) {
    const uint32_t high = (trainer_id >> 16) ^ (trainer_id & 0xFFFFu) ^ low ^ step;
    return (high << 16) | low;
}

unsigned int NitroPort_FindPersonality(unsigned int trainer_id, unsigned int old, int shiny,
                                       int gender_ratio, int nature, int which_ability) {
    /* The lowest byte holds gender and Ability, so it changes least. */
    for (uint32_t flip = 0; flip < 256; ++flip) {
        const uint32_t byte = (old ^ flip) & 0xFFu;
        if ((byte & 1u) != (uint32_t)which_ability || !same_gender(gender_ratio, old, byte)) {
            continue;
        }
        for (uint32_t i = 0; i < 2048; ++i) {
            uint32_t found;
            if (shiny) {
                const uint32_t low = ((((old >> 8) + i / 8) & 0xFFu) << 8) | byte;
                found = shiny_with(trainer_id, low, i % 8);
            } else {
                found = (((old >> 8) + i) << 8) | byte;
            }
            if (found % NATURES == (uint32_t)nature &&
                NitroPort_IsShiny(trainer_id, found) == shiny) {
                return found;
            }
        }
    }
    return old;
}

/* -------------------------------------------------------- putting it in it */

enum {
    AT_PERSONALITY = 0,
    AT_FLAGS = 4,
    AT_CHECKSUM = 6,
    AT_BLOCKS = 8,
    BLOCK_BYTES = 32,
    BLOCKS = 4,
    AT_PARTY = AT_BLOCKS + BLOCKS * BLOCK_BYTES,
    PARTY_BYTES = 100,
    MON_BYTES = NITRO_PORT_MON_BYTES,
};

/* Set while the games have that part open unscrambled. */
#define PARTY_OPEN 1u
#define BLOCKS_OPEN 2u

/* The games' own random numbers, laid over the data. Doing it twice undoes
 * it. */
static void scramble(uint8_t *bytes, size_t size, uint32_t seed) {
    for (size_t i = 0; i < size; i += 2) {
        seed = seed * 0x41C64E6Du + 0x6073u;
        bytes[i] ^= (uint8_t)(seed >> 16);
        bytes[i + 1] ^= (uint8_t)(seed >> 24);
    }
}

/* Where each of the four blocks lies, one of their 24 orders. */
static void block_places(uint32_t personality, uint8_t places[BLOCKS]) {
    static const uint8_t k_places[24][BLOCKS] = {
        {0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 3, 1, 2}, {0, 2, 3, 1}, {0, 3, 2, 1},
        {1, 0, 2, 3}, {1, 0, 3, 2}, {2, 0, 1, 3}, {3, 0, 1, 2}, {2, 0, 3, 1}, {3, 0, 2, 1},
        {1, 2, 0, 3}, {1, 3, 0, 2}, {2, 1, 0, 3}, {3, 1, 0, 2}, {2, 3, 0, 1}, {3, 2, 0, 1},
        {1, 2, 3, 0}, {1, 3, 2, 0}, {2, 1, 3, 0}, {3, 1, 2, 0}, {2, 3, 1, 0}, {3, 2, 1, 0},
    };
    memcpy(places, k_places[((personality >> 13) & 31u) % 24u], BLOCKS);
}

void NitroPort_ChangePersonalityBytes(void *mon, unsigned int personality, size_t size_bytes) {
    if (mon == NULL || size_bytes < MON_BYTES) {
        return;
    }
    uint8_t *const bytes = mon;
    uint8_t before[BLOCKS * BLOCK_BYTES];
    uint8_t from[BLOCKS], to[BLOCKS];
    uint32_t old;
    uint16_t flags, checksum;

    memcpy(&old, bytes + AT_PERSONALITY, sizeof(old));
    memcpy(&flags, bytes + AT_FLAGS, sizeof(flags));
    memcpy(&checksum, bytes + AT_CHECKSUM, sizeof(checksum));

    if ((flags & PARTY_OPEN) == 0) {
        scramble(bytes + AT_PARTY, PARTY_BYTES, old);
        scramble(bytes + AT_PARTY, PARTY_BYTES, personality);
    }
    if ((flags & BLOCKS_OPEN) == 0) {
        scramble(bytes + AT_BLOCKS, sizeof(before), checksum);
    }
    /* The checksum is a plain sum, so another order keeps it. */
    memcpy(before, bytes + AT_BLOCKS, sizeof(before));
    block_places(old, from);
    block_places(personality, to);
    for (int i = 0; i < BLOCKS; ++i) {
        memcpy(bytes + AT_BLOCKS + to[i] * BLOCK_BYTES, before + from[i] * BLOCK_BYTES,
               BLOCK_BYTES);
    }
    if ((flags & BLOCKS_OPEN) == 0) {
        scramble(bytes + AT_BLOCKS, sizeof(before), checksum);
    }
    const uint32_t stored = personality;
    memcpy(bytes + AT_PERSONALITY, &stored, sizeof(stored));
}
