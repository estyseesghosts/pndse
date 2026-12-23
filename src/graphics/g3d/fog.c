#include "graphics/g3d/fog.h"

static uint32_t widen5(uint32_t v) {
    return (v << 3) | (v >> 2);
}

uint32_t kj_fog_color(uint32_t ds_color) {
    return widen5(ds_color & 31u) | (widen5((ds_color >> 5) & 31u) << 8) |
           (widen5((ds_color >> 10) & 31u) << 16);
}

/* melonDS's interpolation of FOG_TABLE. The shifted difference wraps at 32
 * bits for large shifts, as melonDS reports the hardware does. */
unsigned kj_fog_density(uint32_t depth, uint32_t offset, unsigned shift, const uint8_t table[34]) {
    uint32_t id = 0;
    uint32_t frac = 0;
    if (depth >= offset) {
        const uint32_t z = ((depth - offset) >> 2) << shift;
        id = z >> 17;
        if (id >= 32) {
            id = 32;
        } else {
            frac = z & 0x1FFFFu;
        }
    }
    const unsigned density =
        (unsigned)(((uint32_t)table[id] * (0x20000u - frac) + (uint32_t)table[id + 1] * frac) >>
                   17);
    return density >= 127u ? 128u : density;
}

void kj_fog_lut(const uint8_t fog_table[32], uint16_t fog_offset, unsigned shift, bool near_is_one,
                float data[KJ_FOG_LUT_FLOATS]) {
    uint8_t table[34];
    table[0] = fog_table[0] & 127u;
    for (unsigned i = 0; i < 32; ++i) {
        table[i + 1] = fog_table[i] & 127u;
    }
    table[33] = table[32];

    const uint32_t offset = (uint32_t)(fog_offset & 0x7FFFu) * 0x200u;
    float previous = 0.0f;
    for (unsigned i = 0; i <= 128; ++i) {
        const unsigned ds = near_is_one ? 128u - i : i;
        const uint32_t depth = (uint32_t)(((uint64_t)ds * 0xFFFFFFu + 64u) / 128u);
        const float keep = 1.0f - (float)kj_fog_density(depth, offset, shift, table) / 128.0f;
        if (i < 128) {
            data[i] = keep;
        }
        if (i != 0) {
            data[127 + i] = keep - previous;
        }
        previous = keep;
    }
}
