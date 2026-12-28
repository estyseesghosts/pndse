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
bool kj_g2d_bg_cache_matches(const kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src,
                             size_t key_bytes) {
    return lc->valid && key_bytes <= sizeof(lc->key) &&
           kj_bytes_same(lc->key, src->key, key_bytes) &&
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
                          uint32_t char_lo, uint32_t char_hi, size_t key_bytes) {
    lc->valid = false;
    if (key_bytes > sizeof(lc->key)) {
        return;
    }
    memcpy(lc->key, src->key, key_bytes);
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

/* P8: watch stamps */
/* Per-range watch stamps for retained-layer scans. INERT BY DEFAULT: no pndse
 * caller enables or feeds them, so every differential hash stays unchanged.
 *
 * A port may opt in only once every writer to a watched range reports through
 * kj_g2d_watch_written. The FLD3D_CI_DarkenCapturedScreen writer in the Gen V
 * port writes VRAM directly and does NOT report; enabling stamps while that
 * hole is open would let a dirty range read clean and skip a needed rebuild.
 *
 * 1 KiB units are stamped on each reported write. A range wholly inside a
 * watched region whose latest stamp is not after the stamp saved with the
 * cached snapshot needs no byte comparison. Any unwatched range returns
 * KJ_G2D_WATCH_UNWATCHED and takes the exact byte comparison. */
#define KJ_G2D_WATCH_UNIT_SHIFT 10u
#define KJ_G2D_WATCH_MAX_BYTES 0xA4000u
#define KJ_G2D_WATCH_UNITS_MAX (KJ_G2D_WATCH_MAX_BYTES >> KJ_G2D_WATCH_UNIT_SHIFT)
#define KJ_G2D_WATCH_REGIONS 6u
#define KJ_G2D_WATCH_TOTAL_UNITS (KJ_G2D_WATCH_REGIONS * KJ_G2D_WATCH_UNITS_MAX)

typedef struct {
    uintptr_t base;
    uint32_t size;
    uint32_t first_unit;
    uint32_t units;
} g2d_watch_region;

typedef struct {
    const kj_g2d_layer_cache *owner;
    uint32_t map, chars;
} g2d_watch_stamps;

static g2d_watch_region s_watch_regions[KJ_G2D_WATCH_REGIONS];
static uint32_t s_watch_region_count;
static uint32_t s_watch_stamps[KJ_G2D_WATCH_TOTAL_UNITS];
static uint32_t s_watch_units_used;
static uint32_t s_watch_now;
static bool s_watch_enabled;
static g2d_watch_stamps s_watch_cache_stamps[2 * 4 + 2];
uint32_t kj_g2d_watch_skipped_bytes;
void kj_g2d_watch_add(const void *memory, size_t size_bytes);

void kj_g2d_watch_init(const void *memory, size_t size_bytes) {
    memset(s_watch_regions, 0, sizeof(s_watch_regions));
    memset(s_watch_stamps, 0, sizeof(s_watch_stamps));
    s_watch_region_count = 0u;
    s_watch_units_used = 0u;
    s_watch_now = 0u;
    memset(s_watch_cache_stamps, 0, sizeof(s_watch_cache_stamps));
    if (memory != NULL && size_bytes != 0u) {
        kj_g2d_watch_add(memory, size_bytes);
    }
}

void kj_g2d_watch_add(const void *memory, size_t size_bytes) {
    uint32_t units;
    g2d_watch_region *r;

    if (memory == NULL || size_bytes == 0u || size_bytes > KJ_G2D_WATCH_MAX_BYTES ||
        s_watch_region_count >= KJ_G2D_WATCH_REGIONS) {
        return;
    }
    for (uint32_t i = 0u; i < s_watch_region_count; ++i) {
        if (s_watch_regions[i].base == (uintptr_t)memory) {
            return;
        }
    }
    units = ((uint32_t)size_bytes + (1u << KJ_G2D_WATCH_UNIT_SHIFT) - 1u) >>
            KJ_G2D_WATCH_UNIT_SHIFT;
    if (s_watch_units_used + units > KJ_G2D_WATCH_TOTAL_UNITS) {
        return;
    }
    r = &s_watch_regions[s_watch_region_count++];
    r->base = (uintptr_t)memory;
    r->size = (uint32_t)size_bytes;
    r->first_unit = s_watch_units_used;
    r->units = units;
    s_watch_units_used += units;
}

void kj_g2d_watch_enable(bool enabled) {
    s_watch_enabled = enabled;
    if (enabled) {
        s_watch_now = 0u;
        memset(s_watch_stamps, 0, sizeof(s_watch_stamps));
        memset(s_watch_cache_stamps, 0, sizeof(s_watch_cache_stamps));
        kj_g2d_watch_skipped_bytes = 0u;
    }
}

uint32_t kj_g2d_watch_now(void) {
    return s_watch_now;
}

void kj_g2d_watch_written(const void *dest, uint32_t size_bytes) {
    const uintptr_t begin = (uintptr_t)dest;
    uintptr_t end;

    if (!s_watch_enabled || dest == NULL || size_bytes == 0u) {
        return;
    }
    end = begin + size_bytes < begin ? UINTPTR_MAX : begin + size_bytes;
    for (uint32_t i = 0u; i < s_watch_region_count; ++i) {
        const g2d_watch_region *reg = &s_watch_regions[i];
        const uintptr_t limit = reg->base + reg->size;
        uint32_t first, last;

        if (begin >= limit || end <= reg->base) {
            continue;
        }
        first = (uint32_t)((begin < reg->base ? reg->base : begin) - reg->base) >>
                KJ_G2D_WATCH_UNIT_SHIFT;
        last = (uint32_t)(((end > limit ? limit : end) - 1u - reg->base)) >>
               KJ_G2D_WATCH_UNIT_SHIFT;
        ++s_watch_now;
        for (uint32_t u = first; u <= last; ++u) {
            s_watch_stamps[reg->first_unit + u] = s_watch_now;
        }
    }
}

uint32_t kj_g2d_watch_latest(const void *range, uint32_t size_bytes) {
    const uintptr_t begin = (uintptr_t)range;
    uintptr_t end;

    if (range == NULL || size_bytes == 0u) {
        return KJ_G2D_WATCH_UNWATCHED;
    }
    end = begin + size_bytes;
    if (end < begin) {
        return KJ_G2D_WATCH_UNWATCHED;
    }
    for (uint32_t i = 0u; i < s_watch_region_count; ++i) {
        const g2d_watch_region *reg = &s_watch_regions[i];
        uint32_t first, last, latest = 0u;

        if (begin < reg->base || end > reg->base + reg->size) {
            continue;
        }
        first = (uint32_t)((begin - reg->base) >> KJ_G2D_WATCH_UNIT_SHIFT);
        last = (uint32_t)((end - 1u - reg->base) >> KJ_G2D_WATCH_UNIT_SHIFT);
        if (last >= reg->units) {
            last = reg->units - 1u;
        }
        for (uint32_t u = first; u <= last; ++u) {
            const uint32_t stamp = s_watch_stamps[reg->first_unit + u];
            if (stamp > latest) {
                latest = stamp;
            }
        }
        return latest;
    }
    return KJ_G2D_WATCH_UNWATCHED;
}

static g2d_watch_stamps *watch_stamps_for(const kj_g2d_layer_cache *lc) {
    g2d_watch_stamps *free_slot = NULL;

    for (unsigned i = 0u; i < sizeof(s_watch_cache_stamps) / sizeof(s_watch_cache_stamps[0]);
         ++i) {
        if (s_watch_cache_stamps[i].owner == lc) {
            return &s_watch_cache_stamps[i];
        }
        if (free_slot == NULL && s_watch_cache_stamps[i].owner == NULL) {
            free_slot = &s_watch_cache_stamps[i];
        }
    }
    if (free_slot != NULL) {
        /* A newly claimed entry has no proven clean snapshot: force one
         * exact comparison before any stamp can authorize a skip. */
        free_slot->owner = lc;
        free_slot->map = KJ_G2D_WATCH_UNWATCHED;
        free_slot->chars = KJ_G2D_WATCH_UNWATCHED;
        return free_slot;
    }
    return NULL;
}

static void watch_stamps_record(const kj_g2d_layer_cache *lc, const uint8_t *vram) {
    g2d_watch_stamps *entry = watch_stamps_for(lc);

    if (entry == NULL) {
        return;
    }
    entry->map = kj_g2d_watch_latest(vram + lc->map_off, lc->map_len);
    entry->chars = kj_g2d_watch_latest(vram + lc->char_lo, lc->char_len);
}

static bool watch_ranges_clean(const kj_g2d_layer_cache *lc, const uint8_t *vram,
                               const g2d_watch_stamps *entry) {
    uint32_t map_stamp, char_stamp;

    if (entry == NULL) {
        return false;
    }
    map_stamp = kj_g2d_watch_latest(vram + lc->map_off, lc->map_len);
    char_stamp = kj_g2d_watch_latest(vram + lc->char_lo, lc->char_len);
    return entry->map != KJ_G2D_WATCH_UNWATCHED &&
           entry->chars != KJ_G2D_WATCH_UNWATCHED &&
           map_stamp != KJ_G2D_WATCH_UNWATCHED && map_stamp <= entry->map &&
           char_stamp != KJ_G2D_WATCH_UNWATCHED && char_stamp <= entry->chars;
}

/* Adoption wrappers: exact comparisons unless every VRAM range the layer
 * consumed is watched and clean. Palette, key, OAM and extended palette
 * comparisons stay exact (small, and often outside a watched VRAM region).
 * A wrapper never mutates the cache; the caller still keeps its snapshot. */
bool kj_g2d_bg_cache_matches_watched(const kj_g2d_layer_cache *lc,
                                     const kj_g2d_bg_cache_source *src, size_t key_bytes) {
    g2d_watch_stamps *entry;

    if (!s_watch_enabled) {
        return kj_g2d_bg_cache_matches(lc, src, key_bytes);
    }
    if (!lc->valid || key_bytes > sizeof(lc->key) ||
        !kj_bytes_same(lc->key, src->key, key_bytes) ||
        !kj_bytes_same(lc->pal, src->pal, 512) || lc->ext_src != src->ext ||
        (src->ext != NULL && !kj_bytes_same(lc->ext, src->ext, 0x2000)) ||
        lc->map_off != src->map_off || lc->map_len != src->map_len) {
        return false;
    }
    entry = watch_stamps_for(lc);
    if (watch_ranges_clean(lc, src->vram, entry)) {
        kj_g2d_watch_skipped_bytes += lc->map_len + lc->char_len;
        return true;
    }
    if (!kj_g2d_map_matches(lc, src->vram, src->vram_size, src->map_off, src->map_len) ||
        !kj_g2d_chars_same(lc, src->vram)) {
        return false;
    }
    if (entry != NULL) {
        watch_stamps_record(lc, src->vram);
    }
    return true;
}

bool kj_g2d_obj_cache_matches_watched(const kj_g2d_layer_cache *lc,
                                      const kj_g2d_obj_cache_source *src) {
    g2d_watch_stamps *entry;

    if (!s_watch_enabled) {
        return kj_g2d_obj_cache_matches(lc, src);
    }
    if (!lc->valid || !kj_bytes_same(lc->key, src->key, 16) ||
        !kj_bytes_same(lc->oam, src->oam, 0x400) ||
        (src->wide_dx != NULL &&
         !kj_bytes_same(lc->oam_wide_dx, src->wide_dx + src->wide_dx_off, 128)) ||
        !kj_bytes_same(lc->pal, src->pal, 512) || lc->ext_src != src->ext ||
        (src->ext != NULL && !kj_bytes_same(lc->ext, src->ext, 0x2000))) {
        return false;
    }
    entry = watch_stamps_for(lc);
    if (watch_ranges_clean(lc, src->vram, entry)) {
        kj_g2d_watch_skipped_bytes += lc->char_len;
        return true;
    }
    if (!kj_g2d_chars_same(lc, src->vram)) {
        return false;
    }
    if (entry != NULL) {
        watch_stamps_record(lc, src->vram);
    }
    return true;
}

/* ------------------------------------------------------- affine retention */

/* Everything the affine quads (and the span's projection of them) depend on,
 * other than VRAM, map, tiles, palettes and the atlas extent. The first 16
 * bytes are BGCNT and the raw affine registers, so an X/Y scroll or a matrix
 * change stops the comparison in the first four words. */
static void affine_key(const kj_g2d_span *c, int bg, bool ext16, const kj_g2d_affine_extent *e,
                       uint8_t key[KJ_G2D_CACHE_KEY_BYTES]) {
    const unsigned base = bg == 2 ? 0x20 : 0x30;

    memset(key, 0, KJ_G2D_CACHE_KEY_BYTES);
    memcpy(key, c->regs + 0x08 + 2 * bg, 2); /* BGCNT: size, wrap, bases */
    memcpy(key + 2, c->regs + base, 16);     /* PA PB PC PD X Y */
    memcpy(key + 18, &c->dispcnt, 4);        /* mode, char/screen bases, ext */
    key[22] = (uint8_t)c->engine;
    key[23] = (uint8_t)(ext16 ? 2 : 1); /* never hit a text or other-kind entry */
    key[24] = (uint8_t)c->y0;
    key[25] = (uint8_t)c->y1;
    key[26] = (uint8_t)((c->nrows ? 1u : 0u) | (c->capture ? 2u : 0u) |
                        (c->edge_stretch ? 4u : 0u) | (c->view != NULL ? 8u : 0u) |
                        (e->ext ? 16u : 0u));
    memcpy(key + 28, &kj_g2d_atlas_generation, 4);
    memcpy(key + 32, &c->bg_vram_size, 4);
    /* The view is applied as a vertex-shader uniform at draw time, not baked
     * into the quads. Include it so a view or target projection change forces
     * a rebuild rather than relying on draw-time state staying in sync. */
    if (c->view != NULL) {
        const float v[4] = {c->view->sx, c->view->sy, c->view->ox, c->view->oy};
        memcpy(key + 36, v, sizeof(v));
    } else {
        const float v[4] = {c->target->scale, c->target->offset_x, 0.0f, 0.0f};
        memcpy(key + 36, v, sizeof(v));
    }
}

#ifndef HGSS_PROFILE_OFF
/* Why an affine layer was rebuilt. The order matches kj_g2d_bg_cache_matches
 * and is only for cold reporting; it never decides whether to reuse. */
static int affine_rebuild_reason(const kj_g2d_layer_cache *lc,
                                 const kj_g2d_bg_cache_source *src,
                                 const uint8_t key[KJ_G2D_CACHE_KEY_BYTES]) {
    if (!lc->valid) {
        return KJ_G2D_AFFINE_REBUILD_ATLAS;
    }
    if (memcmp(lc->key, key, 28) != 0 || memcmp(lc->key + 36, key + 36, 16) != 0) {
        return KJ_G2D_AFFINE_REBUILD_TRANSFORM;
    }
    if (memcmp(lc->key + 28, key + 28, 4) != 0) {
        return KJ_G2D_AFFINE_REBUILD_ATLAS;
    }
    if (!kj_g2d_map_matches(lc, src->vram, src->vram_size, src->map_off, src->map_len)) {
        return KJ_G2D_AFFINE_REBUILD_MAP;
    }
    if (!kj_g2d_chars_same(lc, src->vram)) {
        return KJ_G2D_AFFINE_REBUILD_TILES;
    }
    return KJ_G2D_AFFINE_REBUILD_PALETTE;
}
#endif

/* An affine or extended-affine BG, retained when every byte it consumed is
 * unchanged. Shares the text layer's cache, snapshots and atlas pinning; the
 * kind byte in the key keeps affine and text entries from hitting each other. */
bool kj_g2d_affine_bg_retained(const kj_g2d_span *c, int bg, bool ext16, kj_g2d_drawable *out) {
    kj_g2d_layer_cache *lc = &kj_g2d_bg_cache[c->engine][bg];
    const uint16_t *pal = kj_g2d_pltt_ptr(c->in->mem, c->engine, 0);
    kj_g2d_affine_extent e;
    if (!kj_g2d_affine_extent_for(c, bg, ext16, &e)) {
        lc->valid = false;
        ++kj_g2d_rebuilt_layers;
        return false;
    }
    /* Larger than the snapshot buffer: no retained copy, never a stale one. */
    if (!e.map_fits) {
        lc->valid = false;
        ++kj_g2d_rebuilt_layers;
#ifndef HGSS_PROFILE_OFF
        ++kj_g2d_affine_rebuilt;
        ++kj_g2d_affine_reason[KJ_G2D_AFFINE_REBUILD_MAP];
#endif
        return false;
    }
    _Alignas(uint32_t) uint8_t key[KJ_G2D_CACHE_KEY_BYTES];
    affine_key(c, bg, ext16, &e, key);
    const uint8_t *ext = e.ext ? kj_g2d_ext_bg_slot(c->in, c->engine, bg) : NULL;
    const kj_g2d_bg_cache_source src = {key, pal, c->bg_vram, c->bg_vram_size,
                                        e.map_off, e.map_len, ext};
    if (kj_g2d_bg_cache_matches(lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        out->base = lc->quads;
        out->count = lc->count;
#ifndef HGSS_PROFILE_OFF
        ++kj_g2d_affine_reused;
#endif
        return true;
    }
    if (!kj_g2d_cache_alloc(lc)) {
        ++kj_g2d_rebuilt_layers;
        return false;
    }
    ++kj_g2d_rebuilt_layers;
#ifndef HGSS_PROFILE_OFF
    const int reason = affine_rebuild_reason(lc, &src, key);
    ++kj_g2d_affine_rebuilt;
    ++kj_g2d_affine_reason[reason];
#endif
    if (kj_g2d_bg_tiles_match(lc, &src) &&
        memcmp(lc->key, key, KJ_G2D_CACHE_KEY_BYTES) == 0) {
        /* Only colours changed (a fade or a glow): every quad stands, and
         * the atlas can recolour the pinned slots in place. */
        kj_g2d_recolor(lc->slots, lc->count);
        kj_g2d_bg_keep_colors(lc, &src);
        out->base = lc->quads;
        out->count = lc->count;
        return true;
    }
    kj_g2d_run r;
    memset(&r, 0, sizeof(r));
    r.ext = true;
    r.v = lc->quads;
    r.cap = KJ_G2D_CACHE_QUADS;
    r.slots = lc->slots;
    kj_g2d_affine_bg(c, bg, ext16, &r);
    kj_g2d_bg_cache_keep(lc, &src, r.char_lo == UINT32_MAX ? 0u : r.char_lo, r.char_hi,
                         KJ_G2D_CACHE_KEY_BYTES);
    if (r.incomplete) {
        lc->valid = false;
        ++kj_g2d_atlas_generation;
    }
    lc->count = r.count;
    out->base = lc->quads;
    out->count = r.count;
    return true;
}

/* ----------------------------------------------------------- span retention */

/* The layers whose own registers hold still on all 192 lines. An affine layer
 * can be steady only when its matrix and scroll hold on all lines AND the
 * transform is the shifted (identity) one: its quads are then ordered
 * monotonically by y, so quads_by_row can slice them for each span. A
 * rotated/scaled layer emits rows in texture order, which is not ordered by
 * screen y. */
uint32_t kj_g2d_steady_layers(const kj_line_regs *lines, int engine) {
    const uint8_t(*regs)[KJ_LINE_REG_BYTES] = lines->regs[engine];
    const uint32_t dispcnt = r32(regs[0], 0);
    const unsigned mode = dispcnt & 7u;
    uint32_t steady = 0x10u; /* OBJ reads DISPCNT and OAM */

    if (mode > 5u) {
        return 0;
    }
    /* Text BGs by mode: all, 0-2, 0-1, 0-2, 0-1, 0-1. */
    steady |= mode == 0u ? 0xFu : (mode & 1u) != 0u && mode != 5u ? 0x7u : 0x3u;
    if ((dispcnt & 8u) != 0u && engine == 0) {
        steady &= ~1u; /* BG0 is the 3D picture */
    }
    for (int y = 1; y < 192 && steady != 0u; ++y) {
        if (r32(regs[y], 0) != dispcnt) {
            return 0;
        }
        for (int bg = 0; bg < 4; ++bg) {
            if (r16(regs[y], 0x08 + 2 * bg) != r16(regs[0], 0x08 + 2 * bg) ||
                r32(regs[y], 0x10 + 4 * bg) != r32(regs[0], 0x10 + 4 * bg)) {
                steady &= ~(1u << bg);
            }
        }
    }
    for (int bg = 2; bg < 4; ++bg) {
        const bool is_affine = (mode == 1u && bg == 3) || mode == 2u ||
                               (mode == 4u && bg == 2);
        if (!is_affine) {
            continue;
        }
        const unsigned base = bg == 2 ? 0x20 : 0x30;
        if (r16(regs[0], base) != 0x100 || r16(regs[0], base + 2) != 0 ||
            r16(regs[0], base + 4) != 0 || r16(regs[0], base + 6) != 0x100) {
            continue;
        }
        bool same = true;
        for (int y = 1; y < 192; ++y) {
            if (r16(regs[y], 0x08 + 2 * bg) != r16(regs[0], 0x08 + 2 * bg) ||
                memcmp(regs[y] + base, regs[0] + base, 16) != 0) {
                same = false;
                break;
            }
        }
        if (same) {
            steady |= 1u << bg;
        }
    }
    return steady;
}

