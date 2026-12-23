#ifndef KJ_GRAPHICS_G3D_FOG_H
#define KJ_GRAPHICS_G3D_FOG_H

#include <stdbool.h>
#include <stdint.h>

/*
 * fog.c: the DS's fog registers turned into PICA fog inputs. Pure, so the
 * host tests run it.
 */

/* Floats in FogLut_FromArray's input: 128 values, then 128 differences. */
#define KJ_FOG_LUT_FLOATS 256

/* The DS's density (0..128) at a 24-bit depth. `offset` is in the same
 * units, `shift` is DISP3DCNT bits 8-11, and `table` is FOG_TABLE widened
 * to 34 entries: [0] repeats the first and [33] the last. */
unsigned kj_fog_density(uint32_t depth, uint32_t offset, unsigned shift, const uint8_t table[34]);

/* Entry i is the fraction of the colour that survives at PICA depth i/128,
 * from the FOG_TABLE and FOG_OFFSET registers. `near_is_one` says which way
 * the PICA's depth runs: false when it equals the DS's (0 near), true when
 * it is 1 - the DS's. */
void kj_fog_lut(const uint8_t fog_table[32], uint16_t fog_offset, unsigned shift, bool near_is_one,
                float data[KJ_FOG_LUT_FLOATS]);

/* FOG_COLOR's 15-bit colour as the PICA's 0x00BBGGRR. */
uint32_t kj_fog_color(uint32_t ds_color);

#endif
