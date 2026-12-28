/* Regression for the explicit struct size on NitroPort_ChangePersonality.
 *
 * nitro_port_menu.h:116-118 promises all 236 bytes of a party Pokemon. The
 * 2-argument form keeps that default; a caller may pass a smaller struct and
 * must be refused without touching it.
 */

#include "compat/nitro/include/nitro_port_menu.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MON_BYTES 236u
#define PARTY_OFFSET 136u
#define PARTY_BYTES 100u
#define BLOCK_OFFSET 8u
#define BLOCK_BYTES 128u

static void lay_over(uint8_t *bytes, size_t size, uint32_t seed) {
    for (size_t i = 0; i < size; i += 2) {
        seed = seed * 0x41C64E6Du + 0x6073u;
        bytes[i] ^= (uint8_t)(seed >> 16);
        bytes[i + 1] ^= (uint8_t)(seed >> 24);
    }
}

/* The four block orders chosen by the games' 24-entry table. */
static uint16_t block_word(const uint8_t *plain, int order, int block, int word) {
    static const uint8_t k_orders[4][4] = {{0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 3, 1, 2}};
    uint16_t value;
    memcpy(&value, plain + k_orders[order][block] * 32 + word * 2, sizeof(value));
    return value;
}

static void fill_mon(uint8_t mon[MON_BYTES]) {
    uint16_t sum = 0;

    memset(mon, 0, MON_BYTES);
    for (int block = 0; block < 4; ++block) {
        for (int word = 0; word < 16; ++word) {
            const uint16_t value = (uint16_t)(block * 1000 + word * 7);
            memcpy(mon + BLOCK_OFFSET + block * 32 + word * 2, &value, 2);
            sum = (uint16_t)(sum + value);
        }
    }
    for (size_t i = 0; i < PARTY_BYTES; ++i) {
        mon[PARTY_OFFSET + i] = (uint8_t)(i * 3);
    }
    memcpy(mon + 6, &sum, 2);
    lay_over(mon + BLOCK_OFFSET, BLOCK_BYTES, sum);
    lay_over(mon + PARTY_OFFSET, PARTY_BYTES, 0);
}

/* Order 1 is (25 << 13 | 0xF0000000u) % 24 in the games' table. */
static void check_changed(const uint8_t mon[MON_BYTES], uint32_t personality) {
    uint8_t plain[MON_BYTES];
    uint16_t sum = 0;

    for (int block = 0; block < 4; ++block) {
        for (int word = 0; word < 16; ++word) {
            sum = (uint16_t)(sum + (uint16_t)(block * 1000 + word * 7));
        }
    }
    memcpy(plain, mon, sizeof(plain));
    lay_over(plain + BLOCK_OFFSET, BLOCK_BYTES, sum);
    lay_over(plain + PARTY_OFFSET, PARTY_BYTES, personality);
    for (size_t i = 0; i < PARTY_BYTES; ++i) {
        assert(plain[PARTY_OFFSET + i] == (uint8_t)(i * 3));
    }
    for (int block = 0; block < 4; ++block) {
        for (int word = 0; word < 16; ++word) {
            assert(block_word(plain + BLOCK_OFFSET, 1, block, word) ==
                   (uint16_t)(block * 1000 + word * 7));
        }
    }
}

int main(void) {
    const uint32_t personality = 25u << 13 | 0xF0000000u;
    uint8_t default_mon[MON_BYTES], sized_mon[MON_BYTES], large[240];
    uint8_t expected[MON_BYTES], before[MON_BYTES];
    uint32_t stored;

    fill_mon(default_mon);
    memcpy(sized_mon, default_mon, sizeof(sized_mon));
    memcpy(expected, default_mon, sizeof(expected));

    /* The default form and the explicit 236-byte form agree bit for bit. */
    NitroPort_ChangePersonality(default_mon, personality);
    NitroPort_ChangePersonality(sized_mon, personality, NITRO_PORT_MON_BYTES);
    assert(memcmp(default_mon, sized_mon, sizeof(default_mon)) == 0);
    memcpy(&stored, default_mon, sizeof(stored));
    assert(stored == personality);
    check_changed(default_mon, personality);

    /* A larger caller-owned struct still only touches the first 236 bytes. */
    memset(large, 0xA5, sizeof(large));
    memcpy(large, expected, MON_BYTES);
    NitroPort_ChangePersonality(large, personality, sizeof(large));
    assert(memcmp(large, default_mon, MON_BYTES) == 0);
    for (size_t i = MON_BYTES; i < sizeof(large); ++i) {
        assert(large[i] == 0xA5);
    }

    /* Anything under the contractual 236 bytes is refused, untouched. */
    static const size_t too_small[] = {0, 1, 100, 136, 235};
    for (size_t i = 0; i < sizeof(too_small) / sizeof(too_small[0]); ++i) {
        uint8_t small[240];
        memset(small, 0x5A, sizeof(small));
        memcpy(small, expected, MON_BYTES);
        memcpy(before, expected, sizeof(before));
        NitroPort_ChangePersonality(small, personality, too_small[i]);
        assert(memcmp(small, before, sizeof(before)) == 0);
        for (size_t j = MON_BYTES; j < sizeof(small); ++j) {
            assert(small[j] == 0x5A);
        }
    }
    NitroPort_ChangePersonality(NULL, personality, NITRO_PORT_MON_BYTES);
    return 0;
}
