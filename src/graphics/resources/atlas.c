/*
 * atlas.c: see atlas.h.
 *
 * PICA textures are stored as 8x8 tiles in Morton order, which is exactly
 * the DS's tile granularity: one DS tile becomes one PICA tile, 64 texels
 * (128 bytes) at slot * 64 in texture memory. Memory tile rows run from the
 * top of the image (citro3d/tex3ds convention), so the slot's texel row in
 * the shader's top-down v is (slot / 128) * 8.
 *
 * Lookup: open-addressing hash table (linear probing, backward-shift
 * deletion) from key to slot; slots are evicted by a clock hand that skips
 * slots used in the current frame.
 */

#include "graphics/resources/atlas.h"

#include "diagnostics/log.h"
#include "diagnostics/perf.h"
#include "runtime/kj_bytes.h"

#include <3ds.h>
#include <stddef.h>
#include <string.h>

#define TABLE_SIZE 32768u /* power of two, 2x slots */
#define EMPTY 0xFFFFu

typedef struct slot_info {
    uint64_t key;
    uint32_t pal_version;
    uint32_t last_frame;
    uint8_t bytes[64];
    uint32_t used_idx[8]; /* indices present in this tile (index 0 omitted) */
    uint8_t used;
    uint8_t transparent;
    uint8_t bpp8;
} slot_info;

_Static_assert(offsetof(slot_info, bytes) % 4 == 0,
               "slot_info.bytes must be word-aligned for kj_bytes_same");

static C3D_Tex s_tex;
static bool s_ready;
static uint16_t *s_texels;
static slot_info s_slots[KJ_ATLAS_SLOTS];
static uint16_t s_table[TABLE_SIZE];
static uint32_t s_frame = 1;
static uint32_t s_clock;
static uint8_t s_morton[64];
static kj_atlas_stats s_stats;

static uint32_t hash_key(uint64_t key) {
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(h >> 49) & (TABLE_SIZE - 1u);
}

static void build_morton(void) {
    /* Texel (x, y) of an 8x8 tile, y from the top, -> Morton index: x in
     * the even bits, y in the odd bits, y flipped (PICA tiles are stored
     * bottom row first within the tile). */
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned fy = y; /* verified in Azahar against the oracle (frame 1650) */
            const unsigned m = (x & 1u) | ((fy & 1u) << 1) | ((x & 2u) << 1) | ((fy & 2u) << 2) |
                               ((x & 4u) << 2) | ((fy & 4u) << 3);
            s_morton[y * 8 + x] = (uint8_t)m;
        }
    }
}

bool kj_atlas_init(void) {
    if (!C3D_TexInit(&s_tex, KJ_ATLAS_SIZE, KJ_ATLAS_SIZE, GPU_RGBA5551)) {
        kj_log("[atlas] cannot allocate the %dx%d atlas", KJ_ATLAS_SIZE, KJ_ATLAS_SIZE);
        return false;
    }
    C3D_TexSetFilter(&s_tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    s_texels = (uint16_t *)s_tex.data;
    memset(s_texels, 0, KJ_ATLAS_SIZE * KJ_ATLAS_SIZE * 2);
    memset(s_table, 0xFF, sizeof(s_table));
    memset(s_slots, 0, sizeof(s_slots));
    build_morton();
    s_ready = true;
    return true;
}

void kj_atlas_exit(void) {
    if (s_ready) {
        C3D_TexDelete(&s_tex);
        s_texels = NULL;
        memset(s_table, 0xFF, sizeof(s_table));
        memset(s_slots, 0, sizeof(s_slots));
        s_ready = false;
    }
}

void kj_atlas_begin_frame(void) {
    ++s_frame;
}

C3D_Tex *kj_atlas_texture(void) {
    return &s_tex;
}

void kj_atlas_take_stats(kj_atlas_stats *out) {
    *out = s_stats;
    memset(&s_stats, 0, sizeof(s_stats));
}

static uint16_t to_rgba5551(uint16_t c) {
    return (uint16_t)(((c & 31u) << 11) | (((c >> 5) & 31u) << 6) | (((c >> 10) & 31u) << 1) | 1u);
}

void kj_palette_check(kj_palette *p) {
    if (p->checked_frame == s_frame) {
        return;
    }
    p->checked_frame = s_frame;
#ifndef HGSS_PROFILE_OFF
    ++s_stats.pal_checks;
#endif
    if (p->version != 0 && memcmp(p->shadow, p->colors, p->count * 2u) == 0) {
        return;
    }
    uint32_t changed[8] = {0};
#ifndef HGSS_PROFILE_OFF
    unsigned nchanged = 0;
#endif
    for (unsigned i = 1; i < p->count; ++i) {
        if (p->shadow[i] != p->colors[i]) {
            changed[i >> 5] |= 1u << (i & 31u);
#ifndef HGSS_PROFILE_OFF
            ++nchanged;
#endif
        }
    }
    memcpy(p->shadow, p->colors, p->count * 2u);
    for (unsigned i = 0; i < p->count; ++i) {
        p->converted[i] = to_rgba5551(p->shadow[i]);
    }
    p->converted[0] &= 0xFFFEu; /* index 0 is transparent */

    memcpy(p->last_changed, changed, sizeof(changed));
    ++p->version;
#ifndef HGSS_PROFILE_OFF
    ++s_stats.pal_bumps;
    s_stats.pal_indices_changed += nchanged;
#endif
}

static void table_remove(uint64_t key) {
    uint32_t i = hash_key(key);

    while (s_table[i] != EMPTY) {
        if (s_slots[s_table[i]].key == key) {
            break;
        }
        i = (i + 1u) & (TABLE_SIZE - 1u);
    }
    if (s_table[i] == EMPTY) {
        return;
    }
    /* backward-shift deletion */
    uint32_t hole = i;
    uint32_t j = i;
    for (;;) {
        j = (j + 1u) & (TABLE_SIZE - 1u);
        if (s_table[j] == EMPTY) {
            break;
        }
        const uint32_t home = hash_key(s_slots[s_table[j]].key);
        /* can the entry at j move to the hole? (home not in (hole, j]) */
        const bool between = (hole <= j) ? (home > hole && home <= j) : (home > hole || home <= j);
        if (!between) {
            s_table[hole] = s_table[j];
            hole = j;
        }
    }
    s_table[hole] = EMPTY;
}

static int find_free_slot(void) {
    for (uint32_t n = 0; n < KJ_ATLAS_SLOTS; ++n) {
        const uint32_t s = s_clock;
        s_clock = (s_clock + 1u) % KJ_ATLAS_SLOTS;
        if (!s_slots[s].used) {
            return (int)s;
        }
        if (s_slots[s].last_frame != s_frame) {
            table_remove(s_slots[s].key);
            s_slots[s].used = 0;
#ifndef HGSS_PROFILE_OFF
            ++s_stats.evictions;
#endif
            return (int)s;
        }
    }
    return -1;
}

static void convert(uint16_t slot, const uint8_t *tile, bool bpp8, const kj_palette *pal,
                    slot_info *info) {
    uint16_t *dst = s_texels + (uint32_t)slot * 64u;
    const uint16_t *conv = pal->converted;
    memset(info->used_idx, 0, sizeof(info->used_idx));
    unsigned any = 0;

    if (bpp8) {
        for (unsigned i = 0; i < 64; ++i) {
            const unsigned idx = tile[i];
            any |= idx;
            dst[s_morton[i]] = idx ? conv[idx] : 0;
            if (idx != 0u) {
                info->used_idx[idx >> 5] |= 1u << (idx & 31u);
            }
        }
        memcpy(info->bytes, tile, 64);
    } else {
        for (unsigned i = 0; i < 32; ++i) {
            const unsigned b = tile[i];
            const unsigned lo = b & 15u, hi = b >> 4;
            any |= b;
            dst[s_morton[2 * i]] = lo ? conv[lo] : 0;
            dst[s_morton[2 * i + 1]] = hi ? conv[hi] : 0;
            if (lo != 0u) {
                info->used_idx[0] |= 1u << lo;
            }
            if (hi != 0u) {
                info->used_idx[0] |= 1u << hi;
            }
        }
        memcpy(info->bytes, tile, 32);
    }
    info->transparent = any == 0;
#ifndef HGSS_PROFILE_OFF
    ++s_stats.conversions;
#endif
    kj_perf_count(KJ_COUNT_TILE_CONV, 1);
}

/* Whether a palette newer than the slot's changed a colour the slot shows. A
 * slot only one version behind can test the palette's last change mask
 * against its own indices with eight ANDs. A slot further behind has an
 * unknown change history, so it always reconverts. */
static bool colors_changed(const slot_info *info, const kj_palette *pal) {
#ifndef KJ_ATLAS_NO_SKIP
    if (info->pal_version + 1u == pal->version) {
        for (unsigned w = 0; w < 8; ++w) {
            if ((info->used_idx[w] & pal->last_changed[w]) != 0u) {
                return true;
            }
        }
        return false;
    }
#endif
    return true;
}

/* convert() for a slot whose tile is unchanged: only the texels. */
static void convert_colors(uint16_t slot, const kj_palette *pal, const slot_info *info) {
    uint16_t *dst = s_texels + (uint32_t)slot * 64u;
    const uint16_t *conv = pal->converted;

    if (info->bpp8) {
        for (unsigned i = 0; i < 64; ++i) {
            const unsigned idx = info->bytes[i];
            dst[s_morton[i]] = idx ? conv[idx] : 0;
        }
    } else {
        for (unsigned i = 0; i < 32; ++i) {
            const unsigned lo = info->bytes[i] & 15u, hi = info->bytes[i] >> 4;
            dst[s_morton[2 * i]] = lo ? conv[lo] : 0;
            dst[s_morton[2 * i + 1]] = hi ? conv[hi] : 0;
        }
    }
#ifndef HGSS_PROFILE_OFF
    ++s_stats.conversions;
    ++s_stats.conv_pal_only;
#endif
    kj_perf_count(KJ_COUNT_TILE_CONV, 1);
}

void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    kj_palette *pal = NULL;
    uint32_t pal_id = UINT32_MAX;

    for (uint32_t i = 0; i < count; ++i) {
        slot_info *info = &s_slots[slots[i]];
        const uint32_t id = (uint32_t)(info->key >> 32) & 0xFFFFu;
        if (id != pal_id) {
            pal_id = id;
            pal = &palettes[id];
            kj_palette_check(pal);
        }
        if (info->pal_version == pal->version) {
            continue;
        }
        if (colors_changed(info, pal)) {
            convert_colors(slots[i], pal, info);
        }
        info->pal_version = pal->version;
    }
}

kj_tile_ref kj_atlas_tile(uint32_t source_id, const uint8_t *tile, uint32_t offset, bool bpp8,
                          kj_palette *pal, uint32_t pal_id) {
    kj_tile_ref ref = {0, 0, 0};
    const uint64_t key = ((uint64_t)source_id << 56) | ((uint64_t)(bpp8 ? 1 : 0) << 55) |
                         ((uint64_t)(pal_id & 0xFFFFu) << 32) | offset;
    const size_t nbytes = bpp8 ? 64u : 32u;
    uint32_t i = hash_key(key);

#ifndef HGSS_PROFILE_OFF
    ++s_stats.lookups;
#endif
    while (s_table[i] != EMPTY) {
        slot_info *info = &s_slots[s_table[i]];
        if (info->key == key) {
            const bool pal_changed = info->pal_version != pal->version;
            const bool bytes_changed = !kj_bytes_same(info->bytes, tile, nbytes);
            if (pal_changed || bytes_changed) {
                if (bytes_changed || colors_changed(info, pal)) {
#ifndef HGSS_PROFILE_OFF
                    if (pal_changed && !bytes_changed) {
                        ++s_stats.conv_pal_only;
                    } else if (bytes_changed) {
                        ++s_stats.conv_bytes_changed;
                    }
#endif
                    convert(s_table[i], tile, bpp8, pal, info);
                }
                info->pal_version = pal->version;
            }
            info->last_frame = s_frame;
            ref.slot = s_table[i];
            ref.transparent = info->transparent;
            ref.valid = 1;
            return ref;
        }
        i = (i + 1u) & (TABLE_SIZE - 1u);
    }

    /* Fast path for empty tiles: never take a slot. */
    {
        unsigned any = 0;
        for (size_t k = 0; k < nbytes; ++k) {
            any |= tile[k];
        }
        if (any == 0) {
            ref.transparent = 1;
            ref.valid = 1;
            return ref;
        }
    }

    const int slot = find_free_slot();
    if (slot < 0) {
#ifndef HGSS_PROFILE_OFF
        ++s_stats.full;
#endif
        return ref;
    }
    slot_info *info = &s_slots[slot];
    info->key = key;
    info->used = 1;
    info->bpp8 = bpp8;
    info->last_frame = s_frame;
    info->pal_version = pal->version;
    convert((uint16_t)slot, tile, bpp8, pal, info);
    /* insert (the probe position may have moved if find_free_slot deleted) */
    i = hash_key(key);
    while (s_table[i] != EMPTY) {
        i = (i + 1u) & (TABLE_SIZE - 1u);
    }
    s_table[i] = (uint16_t)slot;
    ref.slot = (uint16_t)slot;
    ref.transparent = info->transparent;
    ref.valid = 1;
    return ref;
}

void kj_atlas_touch(const uint16_t *slots, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        s_slots[slots[i]].last_frame = s_frame;
    }
}
