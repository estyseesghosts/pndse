/*
 * fog_test.c: the fog density and PICA table against a plain reading of the
 * DS formula (GBATEK): with FOG_STEP = 0x400 >> shift in 15-bit depth units,
 * FOG_TABLE[n] is the density at FOG_OFFSET + FOG_STEP * (n + 1), linear in
 * between, constant outside; 127 counts as 128.
 */
#include "graphics/g3d/fog.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int s_failures;

static void check(int ok, const char *what, unsigned shift, uint32_t offset, uint32_t depth) {
    if (!ok && s_failures++ < 10) {
        fprintf(stderr, "FAIL %s: shift %u offset 0x%X depth 0x%X\n", what, shift, offset, depth);
    }
}

/* In 24-bit depth units, quantised to 4 as the hardware drops two bits. The
 * distance past the offset wraps at 2^(32 - shift), as the hardware's 32-bit
 * shifter does (melonDS). */
static unsigned reference(uint32_t depth, uint32_t offset, unsigned shift,
                          const uint8_t fog_table[32]) {
    const uint64_t step = 0x20000u >> shift;
    uint64_t past = depth < offset ? 0 : (depth - offset) / 4;
    past %= (uint64_t)1 << (32 - shift);
    uint64_t density;
    if (past <= step) {
        density = fog_table[0] & 127u;
    } else if (past >= 32 * step) {
        density = fog_table[31] & 127u;
    } else {
        const uint64_t n = past / step - 1;
        const uint64_t into = past % step;
        density = ((fog_table[n] & 127u) * (step - into) + (fog_table[n + 1] & 127u) * into) / step;
    }
    return density >= 127 ? 128 : (unsigned)density;
}

static void widen(const uint8_t fog_table[32], uint8_t table[34]) {
    table[0] = fog_table[0] & 127u;
    for (unsigned i = 0; i < 32; ++i) {
        table[i + 1] = fog_table[i] & 127u;
    }
    table[33] = table[32];
}

static void check_case(const uint8_t fog_table[32], uint16_t fog_offset, unsigned shift,
                       bool near_is_one) {
    uint8_t table[34];
    widen(fog_table, table);
    const uint32_t offset = (uint32_t)(fog_offset & 0x7FFFu) * 0x200u;

    for (uint32_t depth = 0; depth <= 0xFFFFFFu; depth += 251) {
        check(kj_fog_density(depth, offset, shift, table) ==
                  reference(depth, offset, shift, fog_table),
              "density", shift, offset, depth);
    }
    /* every table boundary, and its neighbours */
    for (uint32_t n = 0; n <= 33; ++n) {
        const uint64_t edge = offset + (uint64_t)(0x80000u >> shift) * n;
        for (int d = -4; d <= 4; ++d) {
            const int64_t depth = (int64_t)edge + d;
            if (depth >= 0 && depth <= 0xFFFFFF) {
                check(kj_fog_density((uint32_t)depth, offset, shift, table) ==
                          reference((uint32_t)depth, offset, shift, fog_table),
                      "boundary", shift, offset, (uint32_t)depth);
            }
        }
    }

    float data[KJ_FOG_LUT_FLOATS];
    kj_fog_lut(fog_table, fog_offset, shift, near_is_one, data);
    for (unsigned i = 0; i <= 128; ++i) {
        const uint64_t ds = near_is_one ? 128u - i : i;
        const uint32_t depth = (uint32_t)((ds * 0xFFFFFF + 64) / 128);
        const float keep = 1.0f - (float)reference(depth, offset, shift, fog_table) / 128.0f;
        /* multiples of 1/128: exact in float */
        const float got = i < 128 ? data[i] : data[127] + data[255];
        check(got == keep, "lut value", shift, offset, depth);
        if (i != 0) {
            const uint64_t ds_before = near_is_one ? ds + 1 : ds - 1;
            const uint32_t before = (uint32_t)((ds_before * 0xFFFFFF + 64) / 128);
            const float last = 1.0f - (float)reference(before, offset, shift, fog_table) / 128.0f;
            check(data[127 + i] == keep - last, "lut difference", shift, offset, depth);
        }
    }
}

int main(void) {
    static const uint16_t offsets[] = {0, 1, 0x1000, 0x4000, 0x7555, 0x7F00, 0x7FFF, 0xC000};
    uint8_t tables[3][32];
    for (unsigned i = 0; i < 32; ++i) {
        tables[0][i] = (uint8_t)(i * 4);      /* a ramp */
        tables[1][i] = (uint8_t)(127 - i);    /* starts fully fogged */
        tables[2][i] = (uint8_t)(i * 89 + 5); /* jagged, with bit 7 set in places */
    }
    for (unsigned t = 0; t < 3; ++t) {
        for (unsigned o = 0; o < sizeof(offsets) / sizeof(offsets[0]); ++o) {
            for (unsigned shift = 0; shift < 16; ++shift) {
                check_case(tables[t], offsets[o], shift, false);
                check_case(tables[t], offsets[o], shift, true);
            }
        }
    }
    check(kj_fog_color(0x7FFFu) == 0xFFFFFFu, "white", 0, 0, 0);
    check(kj_fog_color(0x001Fu) == 0x0000FFu, "red", 0, 0, 0);
    check(kj_fog_color(0x1F8000u | 0x7C00u) == 0xFF0000u, "blue, alpha ignored", 0, 0, 0);
    if (s_failures != 0) {
        fprintf(stderr, "fog_test: %d failures\n", s_failures);
        return EXIT_FAILURE;
    }
    puts("PASS fog: density and PICA table match the DS formula");
    return EXIT_SUCCESS;
}
