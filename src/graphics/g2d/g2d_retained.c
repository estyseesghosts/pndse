/*
 * g2d_retained.c: retained-layer storage and exact snapshot comparison.
 *
 * A layer is reusable only when the bytes it consumed are identical: the
 * registers/palette/map snapshot plus the character-byte range and ext
 * palette. The orchestrator decides when to build and draw; this module owns
 * the caches, their persistent allocations and the comparisons.
 */

#include "graphics/g2d/g2d_internal.h"

#include "graphics/resources/atlas.h"
#include "runtime/kj_bytes.h"

#include <stdlib.h>
#include <string.h>

kj_g2d_layer_cache kj_g2d_bg_cache[2][4];
kj_g2d_layer_cache kj_g2d_obj_cache[2];
kj_g2d_screen_memo kj_g2d_memo[2];
uint32_t kj_g2d_skipped_screens, kj_g2d_reused_layers, kj_g2d_rebuilt_layers;
uint32_t kj_g2d_char_bytes_compared;
uint32_t kj_g2d_atlas_generation;
#ifndef HGSS_PROFILE_OFF
uint32_t kj_g2d_affine_reused, kj_g2d_affine_rebuilt, kj_g2d_affine_shifted;
uint32_t kj_g2d_affine_reason[KJ_G2D_AFFINE_REBUILD_REASON_COUNT];
#endif

bool kj_g2d_cache_alloc(kj_g2d_layer_cache *lc) {
    if (lc->quads == NULL) {
        lc->quads = linearAlloc(KJ_G2D_CACHE_QUADS * 4u * sizeof(kj_v2d));
    }
    return lc->quads != NULL;
}

bool kj_g2d_band_alloc(kj_g2d_layer_cache *lc) {
    if (lc->band == NULL) {
        lc->band = linearAlloc(2u * 4u * sizeof(kj_v2d));
    }
    return lc->band != NULL;
}

bool kj_g2d_edge_alloc(kj_g2d_layer_cache *lc) {
    if (lc->edge == NULL) {
        lc->edge = linearAlloc(KJ_G2D_EDGE_QUADS * 4u * sizeof(kj_v2d));
    }
    return lc->edge != NULL;
}

void kj_g2d_layer_cache_reset(kj_g2d_layer_cache *lc) {
    /* chars is malloc'd; quads, band and edge are PICA-visible linear memory.
     * Do not mix the allocator families. */
    free(lc->chars);
    if (lc->quads != NULL) {
        linearFree(lc->quads);
    }
    if (lc->band != NULL) {
        linearFree(lc->band);
    }
    if (lc->edge != NULL) {
        linearFree(lc->edge);
    }
    memset(lc, 0, sizeof(*lc));
}

bool kj_g2d_chars_same(const kj_g2d_layer_cache *lc, const uint8_t *vram) {
#ifndef HGSS_PROFILE_OFF
    kj_g2d_char_bytes_compared += lc->char_len;
#endif
    return lc->char_len == 0 || kj_bytes_same(lc->chars, vram + lc->char_lo, lc->char_len);
}

void kj_g2d_chars_keep(kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t lo, uint32_t hi) {
    if (hi <= lo) {
        lc->char_len = 0;
        return;
    }
    const uint32_t len = hi - lo;
    if (len > lc->char_cap) {
        free(lc->chars);
        lc->chars = malloc(len);
        lc->char_cap = lc->chars != NULL ? len : 0;
    }
    if (lc->chars == NULL) {
        lc->valid = false;
        lc->char_len = 0;
        return;
    }
    memcpy(lc->chars, vram + lo, len);
    lc->char_lo = lo;
    lc->char_len = len;
}

/* A text BG's map is decoded with address & (vram_size - 1), so its logical
 * byte range can wrap. Split it before any pointer arithmetic: reading
 * vram + offset for the full length would leave the allocation. Validate the
 * lengths before subtracting them (Coffeepot §8). */
static bool map_segments(uint32_t vram_size, uint32_t offset, uint32_t length, uint32_t *first,
                         uint32_t *second) {
    if (vram_size == 0u || offset >= vram_size || length > KJ_G2D_MAP_MAX || length > vram_size) {
        return false;
    }
    if (length <= vram_size - offset) {
        *first = length;
        *second = 0u;
    } else {
        *first = vram_size - offset;
        *second = length - *first;
    }
    return true;
}

bool kj_g2d_map_matches(const kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t vram_size,
                        uint32_t offset, uint32_t length) {
    uint32_t first, second;
    if (!map_segments(vram_size, offset, length, &first, &second) || lc->map_off != offset ||
        lc->map_len != length) {
        return false;
    }
    if (!kj_bytes_same(lc->map, vram + offset, first)) {
        return false;
    }
    return second == 0u || kj_bytes_same(lc->map + first, vram, second);
}

void kj_g2d_map_keep(kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t vram_size,
                     uint32_t offset, uint32_t length) {
    uint32_t first, second;
    if (!map_segments(vram_size, offset, length, &first, &second)) {
        lc->valid = false;
        lc->map_off = 0u;
        lc->map_len = 0u;
        return;
    }
    memcpy(lc->map, vram + offset, first);
    if (second != 0u) {
        memcpy(lc->map + first, vram, second);
    }
    lc->map_off = offset;
    lc->map_len = length;
}

/* The compositor decides when to try retention. This module owns whether the
 * saved bytes still prove the layer reusable, and publishes a snapshot only
 * after every source has been copied successfully. */
bool kj_g2d_bg_cache_matches(const kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src) {
    return lc->valid && kj_bytes_same(lc->key, src->key, 16) &&
           kj_bytes_same(lc->pal, src->pal, 512) &&
           kj_g2d_map_matches(lc, src->vram, src->vram_size, src->map_off, src->map_len) &&
           lc->ext_src == src->ext &&
           (src->ext == NULL || kj_bytes_same(lc->ext, src->ext, 0x2000)) &&
           kj_g2d_chars_same(lc, src->vram);
}

bool kj_g2d_bg_tiles_match(const kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src) {
    return lc->valid && lc->ext_src == src->ext &&
           kj_g2d_map_matches(lc, src->vram, src->vram_size, src->map_off, src->map_len) &&
           kj_g2d_chars_same(lc, src->vram);
}

void kj_g2d_bg_keep_colors(kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src) {
    memcpy(lc->pal, src->pal, 512);
    if (src->ext != NULL) {
        memcpy(lc->ext, src->ext, 0x2000);
    }
}

void kj_g2d_bg_cache_keep(kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src,
                          uint32_t char_lo, uint32_t char_hi) {
    lc->valid = false;
    memcpy(lc->key, src->key, 16);
    memcpy(lc->pal, src->pal, 512);
    kj_g2d_map_keep(lc, src->vram, src->vram_size, src->map_off, src->map_len);
    lc->ext_src = src->ext;
    if (src->ext != NULL) {
        memcpy(lc->ext, src->ext, 0x2000);
    }
    kj_g2d_chars_keep(lc, src->vram, char_lo, char_hi);
    const bool map_ok = lc->map_off == src->map_off && lc->map_len == src->map_len;
    const uint32_t want = char_hi > char_lo ? char_hi - char_lo : 0u;
    const bool chars_ok = lc->char_len == want && (want == 0u || lc->chars != NULL);
    lc->valid = map_ok && chars_ok;
}

bool kj_g2d_obj_cache_matches(const kj_g2d_layer_cache *lc, const kj_g2d_obj_cache_source *src) {
    return lc->valid && kj_bytes_same(lc->key, src->key, 16) &&
           kj_bytes_same(lc->oam, src->oam, 0x400) &&
           (src->wide_dx == NULL ||
            kj_bytes_same(lc->oam_wide_dx, src->wide_dx + src->wide_dx_off, 128)) &&
           kj_bytes_same(lc->pal, src->pal, 512) && lc->ext_src == src->ext &&
           (src->ext == NULL || kj_bytes_same(lc->ext, src->ext, 0x2000)) &&
           kj_g2d_chars_same(lc, src->vram);
}

void kj_g2d_obj_cache_keep(kj_g2d_layer_cache *lc, const kj_g2d_obj_cache_source *src,
                           uint32_t char_lo, uint32_t char_hi) {
    lc->valid = false;
    memcpy(lc->key, src->key, 16);
    memcpy(lc->oam, src->oam, 0x400);
    if (src->wide_dx != NULL) {
        memcpy(lc->oam_wide_dx, src->wide_dx + src->wide_dx_off, 128);
    }
    memcpy(lc->pal, src->pal, 512);
    lc->ext_src = src->ext;
    if (src->ext != NULL) {
        memcpy(lc->ext, src->ext, 0x2000);
    }
    kj_g2d_chars_keep(lc, src->vram, char_lo, char_hi);
    const uint32_t want = char_hi > char_lo ? char_hi - char_lo : 0u;
    lc->valid = lc->char_len == want && (want == 0u || lc->chars != NULL);
}
