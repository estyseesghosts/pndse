/*
 * bitmap.h: uploaded direct-colour bitmap textures (public to other GPU
 * modules such as display capture, which shares the cache for bank images).
 */
#ifndef KJ_GRAPHICS_G2D_BITMAP_H
#define KJ_GRAPHICS_G2D_BITMAP_H

#include "runtime/kj_bridge.h"

#include <citro3d.h>
#include <stdbool.h>
#include <stdint.h>

/* Advance the cache's per-frame stamp (pins entries used this frame from
 * eviction until the GPU has finished the frame). */
void kj_bitmap_begin_frame(void);
void kj_bitmap_exit(void);

/* A 16-bit direct-colour source image (rows of BGR555|opaque, src_w x src_h
 * pixels packed at 2 bytes each) in a GPU_RGBA5551 texture of tex_w x tex_h
 * (both powers of two, tex_w == src_w). The cache keys on the source range
 * and dimensions and decides freshness from the VRAM write-watch stamps;
 * an unchanged image is not read again. Returns NULL if the texture cannot
 * be allocated or the source range is not watched. */
C3D_Tex *kj_bitmap_direct_tex(const uint8_t *src, uint32_t src_len, int src_w, int src_h, int tex_w,
                              int tex_h, bool *changed);

/* The 256x192 direct-colour image of a VRAM bank at offset 0 for VRAM
 * display mode: the fresh capture texture when one covers the bank, else
 * the CPU upload of the bank's LCDC bytes. */
C3D_Tex *kj_bitmap_vram_display_tex(const kj_frame_input *in, uint8_t bank, bool *changed);

#endif
