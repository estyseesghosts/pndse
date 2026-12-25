/*
 * textures.c: DS 3D textures -> PICA textures (GPU_3D.md, materials).
 *
 * Formats (GBATEK): 1 A3I5, 2 4-colour, 3 16-colour, 4 256-colour, 5 4x4
 * compressed, 6 A5I3, 7 direct. A3I5/A5I3 become RGBA8 (graded alpha);
 * everything else RGBA5551 (DS colour exact, 1-bit alpha). Conversion is
 * offline-equivalent CPU format conversion at upload, never per frame.
 *
 * Texture slots 0-3 (VRAM A-D, MST 3) and palette slots 0-5 (E/F/G, MST 3)
 * are resolved from VRAMCNT each frame; texel reads cross 128 KiB slots
 * through seg().
 */

#include "graphics/g3d/textures.h"

#include "diagnostics/log.h"
#include "diagnostics/perf.h"
#include "graphics/capture/capture.h"
#include "runtime/kj_bytes.h"
#include "runtime/kj_vram_watch.h"

#include <3ds.h>
#include <stdlib.h>
#include <string.h>

#define CACHE_ENTRIES 384
#define CACHE_BYTES_MAX (5u * 1024u * 1024u)

/* One range of VRAM an entry was made from, as last compared in full: it need
 * not be read again until something writes to it (kj_vram_watch.h). */
typedef struct tex_source {
    const uint8_t *live; /* NULL: compare in full */
    uint32_t stamp;      /* the watch's stamp before that compare */
    uint32_t probe;      /* next byte the spot check reads */
} tex_source;

typedef struct tex_entry {
    uint32_t key_param;
    uint32_t key_pltt;
    C3D_Tex tex;
    uint8_t *shadow; /* source texel bytes (+ 4x4 index bytes) */
    uint32_t shadow_len;
    uint8_t *pal_shadow;
    uint32_t pal_len;
    uint32_t fmt;
    /* Format 5 selects its palette range per 4x4 block, so it has no
     * per-entry palette shadow. It is valid only while the mapped palette
     * bytes are unchanged; see the palette-generation check below. */
    uint32_t pal_gen;
    uint32_t last_frame;
    uint32_t checked_frame;
    uint32_t bytes;
    bool used;
    tex_source data, index, pal;
} tex_entry;

#define PROBE_BYTES 32u
#define PROBE_MAX_LOGS 8u
static uint32_t s_unreported; /* spot checks that found an unreported write */

static tex_entry s_cache[CACHE_ENTRIES];
static uint32_t s_cache_bytes;
static uint32_t s_frame = 1;
static const uint8_t *s_tex_slot[4];
static int8_t s_tex_bank[4]; /* bank index 0..3 mapped to each texture slot, or -1 */
static const uint8_t *s_pal_slot[6];

/* A format-5 block picks a palette address from its index word, so one
 * entry can depend on bytes anywhere in the six mapped palette slots.
 * Rather than pretend pal_len == 0 means "no palette dependency", compare
 * the mapped slots with a snapshot once per frame and bump a generation
 * when either a mapping or any mapped byte changes. A compressed entry
 * records the generation it decoded under and is reconverted when that
 * differs. This invalidates more than strictly necessary, but it is exact,
 * bounded and has no per-block bookkeeping. The 96 KiB comparison runs once
 * per frame in kj_tex_begin_frame. */
#define PAL_SLOT_BYTES 0x4000u
#define PAL_SLOT_COUNT 6u
static uint32_t s_pal_gen = 1;
static bool s_pal_checked; /* the generation covers this frame */
static uint8_t s_pal_snapshot[PAL_SLOT_COUNT][PAL_SLOT_BYTES];
static bool s_pal_snapshot_valid[PAL_SLOT_COUNT];
static uint8_t s_morton[64];
static kj_tex_stats s_stats;
static int s_last_hit = -1;
/* Entry hints by key hash: a draw used to scan all 384 entries whenever it
 * changed texture (Goldenrod: ~120 draws a frame). A hint is only a guess;
 * the entry's key is always compared, so a stale hint costs one compare. */
#define HINTS 256u
static int16_t s_hint[HINTS];

static unsigned hint_of(uint32_t key, uint32_t pkey) {
    return ((key ^ (pkey * 0x9E3779B1u)) * 2654435761u) >> 24;
}

static void build_morton(void) {
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned fy = y; /* verified in Azahar against the oracle (frame 1650) */
            s_morton[y * 8 + x] = (uint8_t)((x & 1u) | ((fy & 1u) << 1) | ((x & 2u) << 1) |
                                            ((fy & 2u) << 2) | ((x & 4u) << 2) | ((fy & 4u) << 3));
        }
    }
}

void kj_tex_init(void) {
    memset(s_cache, 0, sizeof(s_cache));
    memset(s_hint, 0xFF, sizeof(s_hint));
    memset(s_pal_snapshot_valid, 0, sizeof(s_pal_snapshot_valid));
    s_pal_gen = 1;
    build_morton();
}

static void entry_free(tex_entry *e) {
    if (!e->used) {
        return;
    }
    C3D_TexDelete(&e->tex);
    free(e->shadow);
    free(e->pal_shadow);
    s_cache_bytes -= e->bytes;
    memset(e, 0, sizeof(*e));
}

void kj_tex_exit(void) {
    for (int i = 0; i < CACHE_ENTRIES; ++i) {
        entry_free(&s_cache[i]);
    }
}

/* The generation of the mapped palette slots, for format-5 entries. The first
 * call in a frame compares the slots with their snapshots; a mapping or
 * content change since the last compared frame bumps it. It reads up to 96 KiB
 * of VRAM and as much snapshot, so a frame without format-5 textures must not
 * reach it. */
static uint32_t palette_generation(void) {
    if (s_pal_checked) {
        return s_pal_gen;
    }
    s_pal_checked = true;
    bool changed = false;
#ifndef HGSS_PROFILE_OFF
    uint32_t bytes_compared = 0;
    uint32_t bytes_copied = 0;
#endif
    for (unsigned s = 0; s < PAL_SLOT_COUNT; ++s) {
        const uint8_t *slot = s_pal_slot[s];
        if (slot == NULL) {
            if (s_pal_snapshot_valid[s]) {
                s_pal_snapshot_valid[s] = false;
                changed = true;
            }
            continue;
        }
        if (!s_pal_snapshot_valid[s]) {
            memcpy(s_pal_snapshot[s], slot, PAL_SLOT_BYTES);
#ifndef HGSS_PROFILE_OFF
            bytes_copied += PAL_SLOT_BYTES; /* a snapshot write is not a comparison */
#endif
            s_pal_snapshot_valid[s] = true;
            changed = true;
            continue;
        }
#ifndef HGSS_PROFILE_OFF
        /* Count the logical comparison whether or not it says "equal". */
        bytes_compared += PAL_SLOT_BYTES;
#endif
        if (!kj_bytes_same(s_pal_snapshot[s], slot, PAL_SLOT_BYTES)) {
#ifndef HGSS_PROFILE_OFF
            bytes_copied += PAL_SLOT_BYTES;
#endif
            memcpy(s_pal_snapshot[s], slot, PAL_SLOT_BYTES);
            changed = true;
        }
    }
#ifndef HGSS_PROFILE_OFF
    s_stats.palette_bytes_compared += bytes_compared;
    s_stats.palette_bytes_copied += bytes_copied;
#endif
    if (changed) {
        ++s_pal_gen;
#ifndef HGSS_PROFILE_OFF
        ++s_stats.palette_generation_bumps;
#endif
    }
    return s_pal_gen;
}

void kj_tex_begin_frame(const kj_frame_input *in) {
    const kj_vram_bank *b = in->banks;
    const uint8_t *lcdc = in->mem->lcdc_vram;

    ++s_frame;
    for (int s = 0; s < 4; ++s) {
        s_tex_slot[s] = NULL;
        s_tex_bank[s] = -1;
    }
    for (int i = 0; i < 4; ++i) { /* A-D */
        if (b[i].enabled && b[i].mst == 3) {
            s_tex_slot[b[i].ofs & 3] = lcdc + b[i].lcdc_offset;
            s_tex_bank[b[i].ofs & 3] = (int8_t)i;
        }
    }
    for (int s = 0; s < 6; ++s) {
        s_pal_slot[s] = NULL;
    }
    if (b[4].enabled && b[4].mst == 3) { /* E: slots 0-3 */
        for (int s = 0; s < 4; ++s) {
            s_pal_slot[s] = lcdc + b[4].lcdc_offset + s * 0x4000;
        }
    }
    for (int i = 5; i <= 6; ++i) { /* F, G: OFS 0,1,2,3 -> slot 0,1,4,5 */
        if (b[i].enabled && b[i].mst == 3) {
            static const int SLOT[4] = {0, 1, 4, 5};
            s_pal_slot[SLOT[b[i].ofs & 3]] = lcdc + b[i].lcdc_offset;
        }
    }
    s_pal_checked = false;
}

/* True when every texture-VRAM chunk of [addr, addr+len) has a mapped slot.
 * Used as a preflight so a gather never stops halfway and leaves a shadow
 * describing a mix of old and new bytes. */
static bool tex_mapped(uint32_t addr, uint32_t len) {
    while (len > 0) {
        const unsigned slot = (addr >> 17) & 3u;
        const uint32_t off = addr & 0x1FFFFu;
        uint32_t n = 0x20000u - off;
        if (n > len) {
            n = len;
        }
        if (s_tex_slot[slot] == NULL) {
            return false;
        }
        addr += n;
        len -= n;
    }
    return true;
}

static bool pal_mapped(uint32_t addr, uint32_t len) {
    while (len > 0) {
        const unsigned slot = addr >> 14;
        const uint32_t off = addr & 0x3FFFu;
        uint32_t n = 0x4000u - off;
        if (n > len) {
            n = len;
        }
        if (slot >= PAL_SLOT_COUNT || s_pal_slot[slot] == NULL) {
            return false;
        }
        addr += n;
        len -= n;
    }
    return true;
}

/* One mapped VRAM byte, or -1 when the slot is unmapped. */
static int tex_byte(uint32_t addr) {
    const unsigned slot = (addr >> 17) & 3u;
    if (s_tex_slot[slot] == NULL) {
        return -1;
    }
    return s_tex_slot[slot][addr & 0x1FFFFu];
}

/* Gather `len` bytes at texture-VRAM address `addr` (0..0x7FFFF).
 * Callers run after tex_mapped(), so this cannot stop halfway. */
static bool gather(uint8_t *dst, uint32_t addr, uint32_t len) {
    if (!tex_mapped(addr, len)) {
        return false;
    }
    while (len > 0) {
        const unsigned slot = (addr >> 17) & 3u;
        const uint32_t off = addr & 0x1FFFFu;
        uint32_t n = 0x20000u - off;
        if (n > len) {
            n = len;
        }
        if (s_tex_slot[slot] == NULL) {
            return false;
        }
        memcpy(dst, s_tex_slot[slot] + off, n);
        dst += n;
        addr += n;
        len -= n;
    }
    return true;
}

/* Compare texture memory with a shadow in place, without gathering it into
 * a scratch copy first (one read stream instead of copy + compare: this
 * runs for every texture used, every frame). 1 = differs, 0 = same,
 * -1 = a slot is unmapped. */
static int differs(const uint8_t *shadow, uint32_t addr, uint32_t len) {
    while (len > 0) {
        const unsigned slot = (addr >> 17) & 3u;
        const uint32_t off = addr & 0x1FFFFu;
        uint32_t n = 0x20000u - off;
        if (n > len) {
            n = len;
        }
        if (s_tex_slot[slot] == NULL) {
            return -1;
        }
        if (!kj_bytes_same(shadow, s_tex_slot[slot] + off, n)) {
            return 1;
        }
        shadow += n;
        addr += n;
        len -= n;
    }
    return 0;
}

/* The live bytes of a range that lies in one mapped slot, else NULL. */
static const uint8_t *tex_span(uint32_t addr, uint32_t len) {
    const uint32_t off = addr & 0x1FFFFu;
    const uint8_t *slot = s_tex_slot[(addr >> 17) & 3u];

    return slot != NULL && len <= 0x20000u - off ? slot + off : NULL;
}

static const uint8_t *pal_span(uint32_t addr, uint32_t len) {
    const uint32_t off = addr & 0x3FFFu;
    const unsigned slot = addr >> 14;

    if (slot >= PAL_SLOT_COUNT || s_pal_slot[slot] == NULL || len > PAL_SLOT_BYTES - off) {
        return NULL;
    }
    return s_pal_slot[slot] + off;
}

/* Has nothing written to the range since it was last compared? One cache
 * line of it is compared all the same, a different one each time, so a write
 * that was not reported is found and logged instead of showing for good. */
static bool source_unwritten(tex_source *src, const uint8_t *live, const uint8_t *shadow,
                             uint32_t len) {
    if (live == NULL || live != src->live || kj_vram_watch_latest(live, len) > src->stamp) {
        return false;
    }
    if (src->probe >= len) {
        src->probe = 0;
    }
    const uint32_t at = src->probe;
    const uint32_t n = len - at < PROBE_BYTES ? len - at : PROBE_BYTES;
    src->probe = at + n;
    bool same = kj_bytes_same(shadow + at, live + at, n);
#ifdef KJ_DL_VERIFY
    same = same && kj_bytes_same(shadow, live, len);
#endif
    if (!same) {
        src->live = NULL;
        if (s_unreported++ < PROBE_MAX_LOGS) {
            kj_log("[texwatch] MISMATCH %p (%lu bytes): unreported write", (const void *)live,
                   (unsigned long)len);
        }
    }
    return same;
}

/* The range equals the entry's copy, compared after `stamp` was read. */
static void source_compared(tex_source *src, const uint8_t *live, uint32_t stamp) {
    src->live = live;
    src->stamp = stamp;
}

static bool gather_pal(uint8_t *dst, uint32_t addr, uint32_t len) {
    if (!pal_mapped(addr, len)) {
        return false;
    }
    while (len > 0) {
        const unsigned slot = addr >> 14;
        const uint32_t off = addr & 0x3FFFu;
        uint32_t n = 0x4000u - off;
        if (n > len) {
            n = len;
        }
        if (slot >= 6 || s_pal_slot[slot] == NULL) {
            return false;
        }
        memcpy(dst, s_pal_slot[slot] + off, n);
        dst += n;
        addr += n;
        len -= n;
    }
    return true;
}

static uint16_t rgba5551(uint16_t c, bool opaque) {
    return (uint16_t)(((c & 31u) << 11) | (((c >> 5) & 31u) << 6) | (((c >> 10) & 31u) << 1) |
                      (opaque ? 1u : 0u));
}

static uint32_t rgba8(uint16_t c, unsigned a8) {
    const uint32_t r = c & 31u, g = (c >> 5) & 31u, b = (c >> 10) & 31u;
    return (((r << 3) | (r >> 2)) << 24) | (((g << 3) | (g >> 2)) << 16) |
           (((b << 3) | (b >> 2)) << 8) | a8;
}

typedef struct desc {
    unsigned fmt, w, h;
    uint32_t addr, pal_addr;
    bool color0_transparent;
    uint32_t data_len, index_addr, index_len, pal_len;
} desc;

static bool describe(uint32_t p, uint32_t pltt, desc *d) {
    d->fmt = (p >> 26) & 7u;
    d->w = 8u << ((p >> 20) & 7u);
    d->h = 8u << ((p >> 23) & 7u);
    d->addr = (p & 0xFFFFu) << 3;
    d->color0_transparent = (p >> 29) & 1u;
    d->pal_addr = d->fmt == 2 ? (pltt & 0x1FFFu) << 3 : (pltt & 0x1FFFu) << 4;
    d->index_len = 0;
    d->index_addr = 0;
    const uint32_t texels = d->w * d->h;
    switch (d->fmt) {
    case 1:
        d->data_len = texels;
        d->pal_len = 64;
        break;
    case 2:
        d->data_len = texels / 4;
        d->pal_len = 8;
        break;
    case 3:
        d->data_len = texels / 2;
        d->pal_len = 32;
        break;
    case 4:
        d->data_len = texels;
        d->pal_len = 512;
        break;
    case 5:
        d->data_len = texels / 4;
        d->index_len = texels / 8;
        d->index_addr =
            0x20000u + ((d->addr & 0x1FFFFu) >> 1) + ((d->addr >= 0x40000u) ? 0x10000u : 0);
        d->pal_len = 0; /* palette reach depends on the blocks: compared via the decode */
        break;
    case 6:
        d->data_len = texels;
        d->pal_len = 16;
        break;
    case 7:
        d->data_len = texels * 2;
        d->pal_len = 0;
        break;
    default:
        return false;
    }
    return true;
}

/* Preflight a format-5 entry's per-block palette reads from the live index
 * stream, without touching the entry's shadow. */
static bool fmt5_pal_ready(const desc *d) {
    const unsigned bw = d->w / 4u;
    for (unsigned by = 0; by < d->h / 4u; ++by) {
        for (unsigned bx = 0; bx < bw; ++bx) {
            const unsigned b = by * bw + bx;
            const int lo = tex_byte(d->index_addr + b * 2u);
            const int hi = tex_byte(d->index_addr + b * 2u + 1u);
            if (lo < 0 || hi < 0) {
                return false;
            }
            const uint16_t ix = (uint16_t)(lo | (hi << 8));
            if (!pal_mapped(d->pal_addr + (ix & 0x3FFFu) * 4u, 8)) {
                return false;
            }
        }
    }
    return true;
}

/* Everything decode() reads must be mapped before an entry's shadow or
 * texture is modified. */
static bool source_ready(const desc *d) {
    if (!tex_mapped(d->addr, d->data_len)) {
        return false;
    }
    if (d->index_len != 0 && !tex_mapped(d->index_addr, d->index_len)) {
        return false;
    }
    if (d->pal_len != 0 && !pal_mapped(d->pal_addr, d->pal_len)) {
        return false;
    }
    if (d->fmt == 5 && !fmt5_pal_ready(d)) {
        return false;
    }
    return true;
}

static inline uint32_t swz(unsigned x, unsigned y, unsigned w) {
    return (((y >> 3) * (w >> 3) + (x >> 3)) << 6) + s_morton[((y & 7u) << 3) | (x & 7u)];
}

static uint16_t lerp555(uint16_t a, uint16_t b, unsigned wa, unsigned wb, unsigned den) {
    unsigned r = ((a & 31u) * wa + (b & 31u) * wb) / den;
    unsigned g = (((a >> 5) & 31u) * wa + ((b >> 5) & 31u) * wb) / den;
    unsigned bl = (((a >> 10) & 31u) * wa + ((b >> 10) & 31u) * wb) / den;
    return (uint16_t)(r | (g << 5) | (bl << 10));
}

/* Decode into tex->data. src = texel bytes, idx = 4x4 index bytes. */
static bool decode(const desc *d, const uint8_t *src, const uint8_t *idx, C3D_Tex *tex) {
    const unsigned w = d->w, h = d->h;
    static uint16_t pal[256];
    uint8_t palbuf[512];

    if (d->pal_len > 0) {
        if (!gather_pal(palbuf, d->pal_addr, d->pal_len)) {
#ifndef HGSS_PROFILE_OFF
            ++s_stats.missing_bank;
#endif
            return false;
        }
        memcpy(pal, palbuf, d->pal_len);
    }
    if (d->fmt == 1 || d->fmt == 6) {
        uint32_t *out = (uint32_t *)tex->data;
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) {
                const uint8_t t = src[y * w + x];
                unsigned i, a;
                if (d->fmt == 1) {
                    i = t & 31u;
                    a = t >> 5;
                    a = (a << 5) | (a << 2) | (a >> 1);
                } else {
                    i = t & 7u;
                    a = t >> 3;
                    a = (a << 3) | (a >> 2);
                }
                out[swz(x, y, w)] = rgba8(pal[i], a);
            }
        }
        return true;
    }
    uint16_t *out = (uint16_t *)tex->data;
    switch (d->fmt) {
    case 2:
    case 3:
    case 4: {
        const unsigned bits = d->fmt == 2 ? 2u : d->fmt == 3 ? 4u : 8u;
        const unsigned mask = (1u << bits) - 1u;
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) {
                const uint32_t bit = (y * w + x) * bits;
                const unsigned i = (src[bit >> 3] >> (bit & 7u)) & mask;
                const bool opaque = !(d->color0_transparent && i == 0);
                out[swz(x, y, w)] = rgba5551(pal[i], opaque);
            }
        }
        return true;
    }
    case 7:
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) {
                const uint16_t c =
                    (uint16_t)(src[(y * w + x) * 2] | (src[(y * w + x) * 2 + 1] << 8));
                out[swz(x, y, w)] = rgba5551(c, (c & 0x8000u) != 0);
            }
        }
        return true;
    case 5: {
        const unsigned bw = w / 4;
        for (unsigned by = 0; by < h / 4; ++by) {
            for (unsigned bx = 0; bx < bw; ++bx) {
                const unsigned b = by * bw + bx;
                const uint32_t texel = (uint32_t)src[b * 4] | ((uint32_t)src[b * 4 + 1] << 8) |
                                       ((uint32_t)src[b * 4 + 2] << 16) |
                                       ((uint32_t)src[b * 4 + 3] << 24);
                const uint16_t ix = (uint16_t)(idx[b * 2] | (idx[b * 2 + 1] << 8));
                const unsigned mode = ix >> 14;
                uint8_t pb[8];
                uint16_t c[4];
                bool trans3 = false;
                if (!gather_pal(pb, d->pal_addr + (ix & 0x3FFFu) * 4u, 8)) {
#ifndef HGSS_PROFILE_OFF
                    ++s_stats.missing_bank;
#endif
                    return false;
                }
                for (int k = 0; k < 4; ++k) {
                    c[k] = (uint16_t)(pb[k * 2] | (pb[k * 2 + 1] << 8));
                }
                switch (mode) {
                case 0:
                    trans3 = true;
                    break;
                case 1:
                    c[2] = lerp555(c[0], c[1], 1, 1, 2);
                    trans3 = true;
                    break;
                case 2:
                    break;
                default:
                    c[2] = lerp555(c[0], c[1], 5, 3, 8);
                    c[3] = lerp555(c[0], c[1], 3, 5, 8);
                    break;
                }
                for (unsigned y = 0; y < 4; ++y) {
                    for (unsigned x = 0; x < 4; ++x) {
                        const unsigned i = (texel >> ((y * 4 + x) * 2)) & 3u;
                        out[swz(bx * 4 + x, by * 4 + y, w)] = rgba5551(c[i], !(trans3 && i == 3));
                    }
                }
            }
        }
        return true;
    }
    default:
        return false;
    }
}

static int find_victim(void) {
    int best = -1;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < CACHE_ENTRIES; ++i) {
        if (!s_cache[i].used) {
            return i;
        }
        if (s_cache[i].last_frame != s_frame && s_cache[i].last_frame < oldest) {
            oldest = s_cache[i].last_frame;
            best = i;
        }
    }
    return best;
}

/* Is the cached entry's source unchanged? (once per frame) */
static bool still_valid(tex_entry *e, const desc *d) {
    /* A compressed entry depends on palette bytes selected by its index
     * words; the per-frame generation is the exact, bounded stand-in for a
     * palette shadow. */
    if (e->fmt == 5 && e->pal_gen != palette_generation()) {
        return false;
    }
    if (e->checked_frame == s_frame) {
        return true;
    }
    e->checked_frame = s_frame;
    const uint32_t stamp = kj_vram_watch_now();
    const uint8_t *const data_live = tex_span(d->addr, d->data_len);
    const uint8_t *const index_live =
        d->index_len != 0 ? tex_span(d->index_addr, d->index_len) : NULL;
    const bool data_known = source_unwritten(&e->data, data_live, e->shadow, d->data_len);
    const bool index_known =
        d->index_len == 0 ||
        source_unwritten(&e->index, index_live, e->shadow + d->data_len, d->index_len);
    const uint32_t total = (data_known ? 0u : d->data_len) + (index_known ? 0u : d->index_len);
    (void)total;
    const int data = data_known ? 0 : differs(e->shadow, d->addr, d->data_len);
    const int index =
        index_known ? 0 : differs(e->shadow + d->data_len, d->index_addr, d->index_len);
    if (data < 0 || index < 0) {
        return true; /* bank unmapped this frame: keep what we have */
    }
#ifndef HGSS_PROFILE_OFF
    s_stats.compared_bytes += total;
#endif
    kj_perf_count(KJ_COUNT_TEX_BYTES, total);
    if (data || index) {
        return false;
    }
    if (!data_known) {
        source_compared(&e->data, data_live, stamp);
    }
    if (!index_known) {
        source_compared(&e->index, index_live, stamp);
    }
    const uint8_t *const pal_live = e->pal_len != 0 ? pal_span(d->pal_addr, e->pal_len) : NULL;
    if (e->pal_len && !source_unwritten(&e->pal, pal_live, e->pal_shadow, e->pal_len)) {
        uint8_t pal[512];
        if (gather_pal(pal, d->pal_addr, e->pal_len) &&
            memcmp(pal, e->pal_shadow, e->pal_len) != 0) {
            return false;
        }
        source_compared(&e->pal, pal_live, stamp);
    }
    return true;
}

C3D_Tex *kj_tex_get(uint32_t tex_param, uint32_t pltt_base) {
    desc d;
    if (!describe(tex_param, pltt_base, &d)) {
        return NULL;
    }
    /* Direct-colour textures whose source is a fresh display-capture result
     * sample the GPU capture texture instead of the bank's CPU bytes. */
    if (d.fmt == 7u && d.data_len != 0u) {
        const unsigned slot = (d.addr >> 17) & 3u;
        const uint32_t off = d.addr & 0x1FFFFu;
        const int bank = s_tex_bank[slot];
        if (bank >= 0 && bank < 4 && d.data_len <= 0x20000u - off) {
            C3D_Tex *cap = kj_capture_texture((uint8_t)bank, off, true, (int)d.w, (int)d.h);
            if (cap != NULL) {
                return cap;
            }
        }
    }
    const uint32_t key = tex_param & 0x3FF0FFFFu; /* not repeat/flip/texgen bits */
    const uint32_t pkey = d.fmt == 7 ? 0 : pltt_base;

    int hit = -1;
    const unsigned h = hint_of(key, pkey);
    const int hint = s_hint[h];
    if (s_last_hit >= 0 && s_cache[s_last_hit].used && s_cache[s_last_hit].key_param == key &&
        s_cache[s_last_hit].key_pltt == pkey) {
        hit = s_last_hit;
    } else if (hint >= 0 && s_cache[hint].used && s_cache[hint].key_param == key &&
               s_cache[hint].key_pltt == pkey) {
        hit = hint;
    } else {
        for (int i = 0; i < CACHE_ENTRIES; ++i) {
            if (s_cache[i].used && s_cache[i].key_param == key && s_cache[i].key_pltt == pkey) {
                hit = i;
                s_hint[h] = (int16_t)i;
                break;
            }
        }
    }
    if (hit >= 0) {
        tex_entry *e = &s_cache[hit];
        e->last_frame = s_frame;
        s_last_hit = hit;
        if (still_valid(e, &d)) {
            return &e->tex;
        }
        /* reconvert in place; preflight first so a failure leaves the old
         * decoded texture and its shadow untouched */
        if (!source_ready(&d)) {
            return &e->tex;
        }
        /* The copies are about to change: compare them in full next time. */
        e->data.live = e->index.live = e->pal.live = NULL;
        if (!gather(e->shadow, d.addr, d.data_len) ||
            (d.index_len && !gather(e->shadow + d.data_len, d.index_addr, d.index_len))) {
            return &e->tex;
        }
        if (e->pal_len) {
            gather_pal(e->pal_shadow, d.pal_addr, e->pal_len);
        }
        if (!decode(&d, e->shadow, e->shadow + d.data_len, &e->tex)) {
            /* Unreachable after source_ready(); if it happens, the shadow no
             * longer describes the texture, so drop the entry rather than
             * keep an incoherent one. */
            entry_free(e);
            s_last_hit = -1;
            return NULL;
        }
        e->pal_gen = e->fmt == 5 ? palette_generation() : 0;
#ifndef HGSS_PROFILE_OFF
        ++s_stats.uploads;
#endif
        kj_perf_count(KJ_COUNT_TEX_UPLOAD, 1);
        return &e->tex;
    }

    /* Preflight before evicting anything: a texture whose source or palette
     * is unmapped has no coherent decode and must not disturb the cache. */
    if (!source_ready(&d)) {
#ifndef HGSS_PROFILE_OFF
        ++s_stats.missing_bank;
#endif
        return NULL;
    }

    const int v = find_victim();
    if (v < 0) {
#ifndef HGSS_PROFILE_OFF
        ++s_stats.full;
#endif
        return NULL;
    }
    entry_free(&s_cache[v]);
    tex_entry *e = &s_cache[v];
    const bool rgba8_fmt = d.fmt == 1 || d.fmt == 6;
    const uint32_t bytes = d.w * d.h * (rgba8_fmt ? 4u : 2u);
    while (s_cache_bytes + bytes > CACHE_BYTES_MAX) {
        const int u = find_victim();
        if (u < 0 || u == v) {
#ifndef HGSS_PROFILE_OFF
            ++s_stats.full;
#endif
            return NULL;
        }
        entry_free(&s_cache[u]);
    }
    if (!C3D_TexInit(&e->tex, (u16)d.w, (u16)d.h, rgba8_fmt ? GPU_RGBA8 : GPU_RGBA5551)) {
#ifndef HGSS_PROFILE_OFF
        ++s_stats.full;
#endif
        return NULL;
    }
    const uint32_t total = d.data_len + d.index_len;
    e->shadow = malloc(total);
    e->pal_len = d.pal_len;
    e->pal_shadow = d.pal_len ? malloc(d.pal_len) : NULL;
    if (e->shadow == NULL || (d.pal_len && e->pal_shadow == NULL) ||
        !gather(e->shadow, d.addr, d.data_len) ||
        (d.index_len && !gather(e->shadow + d.data_len, d.index_addr, d.index_len)) ||
        (d.pal_len && !gather_pal(e->pal_shadow, d.pal_addr, d.pal_len)) ||
        !decode(&d, e->shadow, e->shadow + d.data_len, &e->tex)) {
        C3D_TexDelete(&e->tex);
        free(e->shadow);
        free(e->pal_shadow);
        memset(e, 0, sizeof(*e));
#ifndef HGSS_PROFILE_OFF
        ++s_stats.missing_bank;
#endif
        return NULL;
    }
    C3D_TexSetFilter(&e->tex, GPU_NEAREST, GPU_NEAREST);
    e->used = true;
    e->key_param = key;
    e->key_pltt = pkey;
    e->shadow_len = total;
    e->bytes = bytes;
    e->fmt = d.fmt;
    e->pal_gen = e->fmt == 5 ? palette_generation() : 0;
    e->last_frame = s_frame;
    e->checked_frame = s_frame;
    s_cache_bytes += bytes;
    s_last_hit = v;
    s_hint[h] = (int16_t)v;
#ifndef HGSS_PROFILE_OFF
    ++s_stats.uploads;
#endif
    kj_perf_count(KJ_COUNT_TEX_UPLOAD, 1);
    return &e->tex;
}

void kj_tex_take_stats(kj_tex_stats *out) {
    *out = s_stats;
#ifndef HGSS_PROFILE_OFF
    uint32_t format5 = 0;
    /* Once per 600 frames, so a full scan is cheap here. */
    for (int i = 0; i < CACHE_ENTRIES; ++i) {
        if (s_cache[i].used && s_cache[i].fmt == 5) {
            ++format5;
        }
    }
    out->format5_entries = format5;
#endif
    memset(&s_stats, 0, sizeof(s_stats));
}
