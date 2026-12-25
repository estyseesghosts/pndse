/*
 * g2d_bitmap.c: bitmap background decoding and the direct-colour texture
 * cache, plus VRAM display's bank image.
 *
 * The DS bitmap BGs (128x128, 256x256, 512x256, 512x512; 16-bit direct or
 * 8-bit indexed) and the VRAM display bank are uploaded to linear-memory
 * GPU_RGBA5551 textures. Freshness comes from kj_vram_watch stamps: an
 * unchanged image is not read again, only a small rotating spot check runs.
 * A touched image is re-read and only its touched 8-line tile strips are
 * re-expanded. Indexed images keep a CPU shadow of the index bytes so a
 * palette-only change never re-reads VRAM; only pixels whose palette entry
 * changed are rewritten.
 */
#include "graphics/g2d/g2d_internal.h"

#include "diagnostics/log.h"
#include "graphics/capture/capture.h"
#include "graphics/g2d/bitmap.h"
#include "graphics/pica/gpu.h"
#include "graphics/resources/atlas.h"
#include "runtime/kj_vram_watch.h"

#include <stdlib.h>
#include <string.h>

#define BMP_ENTRIES 8u
#define BMP_BYTES_MAX (2u * 1024u * 1024u)
#define BMP_PROBE_PIXELS 16u
#define BMP_PROBE_MAX_LOGS 8u

typedef struct bmp_entry {
    bool used;
    bool direct;
    const uint8_t *src;
    uint32_t src_len;
    const uint16_t *pal_src;
    int src_w, src_h, tex_w, tex_h;
    C3D_Tex tex;
    uint16_t *texels;
    uint8_t *shadow; /* indexed: the index bytes the texture was built from */
    uint32_t shadow_len;
    kj_palette pal;
    uint32_t stamp;
    uint32_t probe;
    uint32_t probe_frame;
    uint32_t last_frame;
    uint32_t bytes;
} bmp_entry;

static bmp_entry s_entries[BMP_ENTRIES];
static uint32_t s_bytes;
static uint32_t s_frame = 1;
static uint32_t s_logged;

void kj_bitmap_begin_frame(void) {
    ++s_frame;
}

void kj_bitmap_exit(void) {
    for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
        bmp_entry *e = &s_entries[i];
        if (e->used) {
            C3D_TexDelete(&e->tex);
        }
        free(e->shadow);
    }
    memset(s_entries, 0, sizeof(s_entries));
    s_bytes = 0;
    s_logged = 0;
}

static uint32_t morton8(unsigned x, unsigned y) {
    return (x & 1u) | ((y & 1u) << 1) | ((x & 2u) << 1) | ((y & 2u) << 2) | ((x & 4u) << 2) |
           ((y & 4u) << 3);
}

static inline uint32_t tiled_index(int x, int y, int tex_w) {
    const uint32_t tile = (uint32_t)((y >> 3) * (tex_w >> 3) + (x >> 3));
    return tile * 64u + morton8((unsigned)(x & 7), (unsigned)(y & 7));
}

/* DS direct-colour BGR555 | opaque -> PICA RGBA5551 (A1B5G5R5). */
static uint16_t direct_word(uint16_t c) {
    return (uint16_t)(((c & 31u) << 11) | (((c >> 5) & 31u) << 6) | (((c >> 10) & 31u) << 1) |
                      ((c >> 15) & 1u));
}

static void entry_free(bmp_entry *e) {
    if (!e->used) {
        return;
    }
    C3D_TexDelete(&e->tex);
    free(e->shadow);
    s_bytes -= e->bytes;
    memset(e, 0, sizeof(*e));
}

static bool entry_key_match(const bmp_entry *e, const uint8_t *src, uint32_t src_len,
                            const uint16_t *pal_src, int src_w, int src_h, int tex_w, int tex_h,
                            bool direct) {
    return e->used && e->src == src && e->src_len == src_len && e->direct == direct &&
           e->src_w == src_w && e->src_h == src_h && e->tex_w == tex_w && e->tex_h == tex_h &&
           (direct || e->pal_src == pal_src);
}

static bmp_entry *entry_find_or_make(const uint8_t *src, uint32_t src_len, const uint16_t *pal_src,
                                     int src_w, int src_h, int tex_w, int tex_h, bool direct) {
    for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
        if (entry_key_match(&s_entries[i], src, src_len, pal_src, src_w, src_h, tex_w, tex_h,
                            direct)) {
            s_entries[i].last_frame = s_frame;
            return &s_entries[i];
        }
    }
    if (src_w <= 0 || src_h <= 0 || tex_w < src_w || tex_h < src_h) {
        return NULL;
    }
    const uint32_t bytes = (uint32_t)tex_w * (uint32_t)tex_h * 2u;
    if (bytes > BMP_BYTES_MAX) {
        return NULL;
    }
    int victim = -1;
    for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
        if (!s_entries[i].used) {
            victim = (int)i;
            break;
        }
    }
    if (victim < 0) {
        uint32_t oldest = UINT32_MAX;
        for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
            if (s_entries[i].last_frame != s_frame && s_entries[i].last_frame < oldest) {
                oldest = s_entries[i].last_frame;
                victim = (int)i;
            }
        }
    }
    if (victim < 0) {
        return NULL;
    }
    while (s_bytes + bytes > BMP_BYTES_MAX) {
        int old = -1;
        uint32_t old_frame = UINT32_MAX;
        for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
            if (s_entries[i].used && (int)i != victim && s_entries[i].last_frame != s_frame &&
                s_entries[i].last_frame < old_frame) {
                old_frame = s_entries[i].last_frame;
                old = (int)i;
            }
        }
        if (old < 0) {
            return NULL;
        }
        entry_free(&s_entries[old]);
    }
    bmp_entry *e = &s_entries[victim];
    entry_free(e);
    if (!C3D_TexInit(&e->tex, (u16)tex_w, (u16)tex_h, GPU_RGBA5551)) {
        return NULL;
    }
    C3D_TexSetFilter(&e->tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&e->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    e->used = true;
    e->direct = direct;
    e->src = src;
    e->src_len = src_len;
    e->pal_src = pal_src;
    e->src_w = src_w;
    e->src_h = src_h;
    e->tex_w = tex_w;
    e->tex_h = tex_h;
    e->texels = (uint16_t *)e->tex.data;
    e->bytes = bytes;
    e->last_frame = s_frame;
    s_bytes += bytes;
    memset(e->texels, 0, bytes);
    if (!direct) {
        e->shadow_len = (uint32_t)src_w * (uint32_t)src_h;
        e->shadow = malloc(e->shadow_len);
        if (e->shadow == NULL) {
            entry_free(e);
            return NULL;
        }
        e->pal.colors = pal_src;
        e->pal.count = 256;
        e->pal.version = 0;
        e->pal.checked_frame = 0;
    }
    return e;
}

static void put_word(bmp_entry *e, int x, int y, uint16_t word) {
    e->texels[tiled_index(x, y, e->tex_w)] = word;
}

/* Expand source rows [y0, y1) into the tiled texture. Indexed entries read
 * their shadow; direct entries read the source bytes. */
static void upload_rows(bmp_entry *e, int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
        for (int x = 0; x < e->src_w; ++x) {
            uint16_t word = 0;
            if (e->direct) {
                const uint32_t at = (uint32_t)(y * e->src_w + x) * 2u;
                const uint16_t c = (uint16_t)(e->src[at] | (e->src[at + 1u] << 8));
                word = direct_word(c);
            } else {
                const uint8_t idx = e->shadow[(uint32_t)y * (uint32_t)e->src_w + (uint32_t)x];
                if (idx != 0u) {
                    word = e->pal.converted[idx];
                }
            }
            put_word(e, x, y, word);
        }
    }
}

static void shadow_copy_rows(bmp_entry *e, int y0, int y1) {
    const uint32_t from = (uint32_t)y0 * (uint32_t)e->src_w;
    const uint32_t count = (uint32_t)(y1 - y0) * (uint32_t)e->src_w;
    memcpy(e->shadow + from, e->src + from, count);
}

/* Palette-only update: rewrite pixels whose palette index changed. */
static void recolor_changed(bmp_entry *e, const uint32_t changed[8]) {
    for (int y = 0; y < e->src_h; ++y) {
        for (int x = 0; x < e->src_w; ++x) {
            const uint8_t idx = e->shadow[(uint32_t)y * (uint32_t)e->src_w + (uint32_t)x];
            if (idx == 0u) {
                continue;
            }
            if (((changed[idx >> 5] >> (idx & 31u)) & 1u) != 0u) {
                put_word(e, x, y, e->pal.converted[idx]);
            }
        }
    }
}

/* The rotating spot check catches a write the watch was not told about.
 * Direct images compare converted source texels with the texture; indexed
 * images compare source index bytes with the shadow. */
static bool spot_mismatch(bmp_entry *e) {
    if (e->probe_frame == s_frame) {
        return false;
    }
    e->probe_frame = s_frame;
    const uint32_t total = (uint32_t)e->src_w * (uint32_t)e->src_h;
    bool mismatch = false;

    if (e->direct) {
        for (unsigned k = 0; k < BMP_PROBE_PIXELS; ++k) {
            const uint32_t idx = (e->probe + k) % total;
            const uint32_t at = idx * 2u;
            const uint16_t c = (uint16_t)(e->src[at] | (e->src[at + 1u] << 8));
            const int x = (int)(idx % (uint32_t)e->src_w);
            const int y = (int)(idx / (uint32_t)e->src_w);
            if (e->texels[tiled_index(x, y, e->tex_w)] != direct_word(c)) {
                mismatch = true;
                break;
            }
        }
        e->probe = (e->probe + BMP_PROBE_PIXELS) % total;
    } else {
        const uint32_t n = BMP_PROBE_PIXELS < total ? BMP_PROBE_PIXELS : total;
        const uint32_t at = e->probe % total;
        if (at + n <= total) {
            mismatch = memcmp(e->shadow + at, e->src + at, n) != 0;
        } else {
            const uint32_t first = total - at;
            mismatch = memcmp(e->shadow + at, e->src + at, first) != 0 ||
                       memcmp(e->shadow, e->src, n - first) != 0;
        }
        e->probe = (e->probe + n) % total;
    }
    if (mismatch && s_logged < BMP_PROBE_MAX_LOGS) {
        ++s_logged;
        kj_log("[bitmap] unreported write in %dx%d %s image at %p", e->src_w, e->src_h,
               e->direct ? "direct" : "indexed", (const void *)e->src);
    }
    return mismatch;
}

static bool bmp_sync(bmp_entry *e, bool fresh, bool *changed) {
    const uint32_t now = kj_vram_watch_now();
    const uint32_t range_latest = kj_vram_watch_latest(e->src, e->src_len);
    const bool unwatched = range_latest == KJ_VRAM_UNWATCHED;
    const bool range_changed = fresh || unwatched || kj_range_written_since(range_latest, e->stamp);
    bool palette_changed = false;
    bool palette_full = false;
    uint32_t pal_old_version = 0;

    if (!e->direct) {
        pal_old_version = e->pal.version;
        kj_palette_check(&e->pal);
        palette_changed = e->pal.version != pal_old_version;
        palette_full =
            palette_changed && (pal_old_version == 0u || e->pal.version - pal_old_version > 1u);
    }
    if (!range_changed && !palette_changed) {
        if (!spot_mismatch(e)) {
            *changed = false;
            return true;
        }
        /* An unreported write: re-read the whole source now. */
        if (!e->direct) {
            memcpy(e->shadow, e->src, e->shadow_len);
        }
        upload_rows(e, 0, e->src_h);
        e->stamp = now;
        *changed = true;
        kj_g2d_note_bitmap_upload();
        return true;
    }

    bool any = false;
    if (fresh || unwatched || (!e->direct && palette_changed && palette_full)) {
        if (!e->direct) {
            memcpy(e->shadow, e->src, e->shadow_len);
        }
        upload_rows(e, 0, e->src_h);
        any = true;
    } else {
        bool strip_dirty[64] = {false}; /* at most 512/8 = 64 strips */
        const int strips = (e->src_h + 7) / 8;
        if (fresh || unwatched) {
            for (int s = 0; s < strips; ++s) {
                strip_dirty[s] = true;
            }
        } else if (range_changed) {
            for (int s = 0; s < strips; ++s) {
                const int y0 = s * 8;
                const int rows = e->src_h - y0 < 8 ? e->src_h - y0 : 8;
                const uint32_t off = (uint32_t)y0 * (uint32_t)e->src_w * (e->direct ? 2u : 1u);
                const uint32_t len = (uint32_t)rows * (uint32_t)e->src_w * (e->direct ? 2u : 1u);
                const uint32_t latest = kj_vram_watch_latest(e->src + off, len);
                if (latest == KJ_VRAM_UNWATCHED || latest > e->stamp) {
                    strip_dirty[s] = true;
                }
            }
        }
        for (int s = 0; s < strips; ++s) {
            if (!strip_dirty[s]) {
                continue;
            }
            const int y0 = s * 8;
            const int y1 = e->src_h - y0 < 8 ? e->src_h : y0 + 8;
            if (!e->direct) {
                shadow_copy_rows(e, y0, y1);
            }
            upload_rows(e, y0, y1);
            any = true;
        }
        if (!e->direct && palette_changed) {
            if (palette_full) {
                upload_rows(e, 0, e->src_h);
            } else {
                recolor_changed(e, e->pal.last_changed);
            }
            any = true;
        }
    }
    e->stamp = now;
    *changed = any;
    if (any) {
        kj_g2d_note_bitmap_upload();
    }
    return true;
}

static bmp_entry *bmp_get(const uint8_t *src, uint32_t src_len, const uint16_t *pal_src, int src_w,
                          int src_h, int tex_w, int tex_h, bool direct, bool *changed) {
    if (changed != NULL) {
        *changed = false;
    }
    if (src == NULL || src_w <= 0 || src_h <= 0 || tex_w < src_w || tex_h < src_h ||
        (uint32_t)src_w * (uint32_t)src_h * (direct ? 2u : 1u) > src_len) {
        return NULL;
    }
    for (unsigned i = 0; i < BMP_ENTRIES; ++i) {
        if (entry_key_match(&s_entries[i], src, src_len, pal_src, src_w, src_h, tex_w, tex_h,
                            direct)) {
            s_entries[i].last_frame = s_frame;
            bool changed_now = false;
            if (!bmp_sync(&s_entries[i], false, &changed_now)) {
                return NULL;
            }
            if (changed != NULL) {
                *changed = changed_now;
            }
            return &s_entries[i];
        }
    }
    bmp_entry *e = entry_find_or_make(src, src_len, pal_src, src_w, src_h, tex_w, tex_h, direct);
    if (e == NULL) {
        return NULL;
    }
    bool changed_now = false;
    if (!bmp_sync(e, true, &changed_now)) {
        return NULL;
    }
    if (changed != NULL) {
        *changed = changed_now;
    }
    return e;
}

C3D_Tex *kj_bitmap_direct_tex(const uint8_t *src, uint32_t src_len, int src_w, int src_h, int tex_w,
                              int tex_h, bool *changed) {
    bmp_entry *e = bmp_get(src, src_len, NULL, src_w, src_h, tex_w, tex_h, true, changed);
    return e != NULL ? &e->tex : NULL;
}

C3D_Tex *kj_bitmap_vram_display_tex(const kj_frame_input *in, uint8_t bank, bool *changed) {
    if (changed != NULL) {
        *changed = false;
    }
    if (in == NULL || in->mem == NULL || bank >= 4u) {
        return NULL;
    }
    C3D_Tex *cap = kj_capture_texture(bank, 0u, true, 256, 192);
    if (cap != NULL) {
        if (changed != NULL) {
            *changed = true;
        }
        return cap;
    }
    const uint32_t lcdc_off = in->banks[bank].lcdc_offset;
    if (lcdc_off + 0x18000u > 0xA4000u) {
        return NULL;
    }
    const uint8_t *src = in->mem->lcdc_vram + lcdc_off;
    return kj_bitmap_direct_tex(src, 0x18000u, 256, 192, 256, 256, changed);
}

/* ---------------------------------------------------------- bitmap BG */

static int32_t sign28(uint32_t v) {
    return (int32_t)(v << 4) >> 4;
}

static void affinity(const kj_g2d_span *c, int bg, int16_t *pa, int16_t *pb, int16_t *pc,
                     int16_t *pd, int32_t *rx, int32_t *ry) {
    const unsigned base = bg == 2 ? 0x20u : 0x30u;
    *pa = (int16_t)r16(c->regs, base + 0u);
    *pb = (int16_t)r16(c->regs, base + 2u);
    *pc = (int16_t)r16(c->regs, base + 4u);
    *pd = (int16_t)r16(c->regs, base + 6u);
    *rx = sign28(r32(c->regs, base + 8u));
    *ry = sign28(r32(c->regs, base + 12u));
}

/* Rounded 1/16-texel value from 1/256 texel, or false when int16 cannot
 * hold it. */
static bool uv16(int64_t t, int16_t *out) {
    int64_t q = t >= 0 ? (t + 8) / 16 : -(((-t) + 8) / 16);
    if (q < -32768 || q > 32767) {
        return false;
    }
    *out = (int16_t)q;
    return true;
}

/* Emit the bitmap BG as a grid of screen-aligned cells with affine vertex
 * texcoords. The common identity/near-1 scale case needs one cell; a cell
 * is split only when its texcoords will not fit int16. */
static bool emit_bitmap_quads(const kj_g2d_span *c, int bg, const kj_bitmap_bg_info *info,
                              kj_g2d_bitmap_draw *out) {
    int16_t pa, pb, pc, pd;
    int32_t rx, ry;

    affinity(c, bg, &pa, &pb, &pc, &pd, &rx, &ry);
    const int64_t width88 = (int64_t)info->width * 256;
    const int64_t height88 = (int64_t)info->height * 256;
    enum { MAX_GRID = (1 << 5) + 1 };
    int16_t gu[MAX_GRID][MAX_GRID];
    int16_t gv[MAX_GRID][MAX_GRID];

    for (unsigned level = 0; level <= 5; ++level) {
        const int nx = 1 << level;
        const int ny = 1 << level;
        const int stepx = 256 / nx;
        const int stepy = 192 / ny;
        bool fits = true;
        for (int j = 0; fits && j <= ny; ++j) {
            for (int i = 0; i <= nx; ++i) {
                const int sx = i * stepx;
                const int sy = j * stepy;
                const int64_t tx = (int64_t)rx + (int64_t)pa * sx + (int64_t)pb * sy;
                const int64_t ty = (int64_t)ry + (int64_t)pc * sx + (int64_t)pd * sy;
                if (!uv16(tx, &gu[j][i]) || !uv16(ty, &gv[j][i])) {
                    fits = false;
                    break;
                }
            }
        }
        if (!fits) {
            continue;
        }
        /* Count the cells that reach the bitmap (all cells when wrapping). */
        uint32_t cells = 0;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                if (info->wrap) {
                    ++cells;
                    continue;
                }
                const int sx0 = i * stepx, sx1 = sx0 + stepx;
                const int sy0 = j * stepy, sy1 = sy0 + stepy;
                const int64_t tx[4] = {
                    (int64_t)rx + (int64_t)pa * sx0 + (int64_t)pb * sy0,
                    (int64_t)rx + (int64_t)pa * sx1 + (int64_t)pb * sy0,
                    (int64_t)rx + (int64_t)pa * sx0 + (int64_t)pb * sy1,
                    (int64_t)rx + (int64_t)pa * sx1 + (int64_t)pb * sy1,
                };
                const int64_t ty[4] = {
                    (int64_t)ry + (int64_t)pc * sx0 + (int64_t)pd * sy0,
                    (int64_t)ry + (int64_t)pc * sx1 + (int64_t)pd * sy0,
                    (int64_t)ry + (int64_t)pc * sx0 + (int64_t)pd * sy1,
                    (int64_t)ry + (int64_t)pc * sx1 + (int64_t)pd * sy1,
                };
                const bool left = tx[0] < 0 && tx[1] < 0 && tx[2] < 0 && tx[3] < 0;
                const bool right =
                    tx[0] >= width88 && tx[1] >= width88 && tx[2] >= width88 && tx[3] >= width88;
                const bool top = ty[0] < 0 && ty[1] < 0 && ty[2] < 0 && ty[3] < 0;
                const bool bottom = ty[0] >= height88 && ty[1] >= height88 && ty[2] >= height88 &&
                                    ty[3] >= height88;
                if (!(left || right || top || bottom)) {
                    ++cells;
                }
            }
        }
        if (cells == 0u) {
            out->first = 0;
            out->count = 0;
            return true;
        }
        uint32_t first;
        kj_v2d *v = kj_gpu_quads_alloc(cells, &first);
        if (v == NULL) {
            return false;
        }
        uint32_t n = 0;
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                const int sx0 = i * stepx, sx1 = sx0 + stepx;
                const int sy0 = j * stepy, sy1 = sy0 + stepy;
                if (!info->wrap) {
                    const int64_t tx0 = (int64_t)rx + (int64_t)pa * sx0 + (int64_t)pb * sy0;
                    const int64_t tx1 = (int64_t)rx + (int64_t)pa * sx1 + (int64_t)pb * sy0;
                    const int64_t tx2 = (int64_t)rx + (int64_t)pa * sx0 + (int64_t)pb * sy1;
                    const int64_t tx3 = (int64_t)rx + (int64_t)pa * sx1 + (int64_t)pb * sy1;
                    const int64_t ty0 = (int64_t)ry + (int64_t)pc * sx0 + (int64_t)pd * sy0;
                    const int64_t ty1 = (int64_t)ry + (int64_t)pc * sx1 + (int64_t)pd * sy0;
                    const int64_t ty2 = (int64_t)ry + (int64_t)pc * sx0 + (int64_t)pd * sy1;
                    const int64_t ty3 = (int64_t)ry + (int64_t)pc * sx1 + (int64_t)pd * sy1;
                    const bool left = tx0 < 0 && tx1 < 0 && tx2 < 0 && tx3 < 0;
                    const bool right =
                        tx0 >= width88 && tx1 >= width88 && tx2 >= width88 && tx3 >= width88;
                    const bool top = ty0 < 0 && ty1 < 0 && ty2 < 0 && ty3 < 0;
                    const bool bottom =
                        ty0 >= height88 && ty1 >= height88 && ty2 >= height88 && ty3 >= height88;
                    if (left || right || top || bottom) {
                        continue;
                    }
                }
                kj_v2d *q = v + n * 4u;
                q[0] = (kj_v2d){(int16_t)sx0, (int16_t)sy0, gu[j][i], gv[j][i], 255, 255, 255, 255};
                q[1] = (kj_v2d){(int16_t)sx1, (int16_t)sy0, gu[j][i + 1], gv[j][i + 1],
                                255,          255,          255,          255};
                q[2] = (kj_v2d){(int16_t)sx0, (int16_t)sy1, gu[j + 1][i], gv[j + 1][i],
                                255,          255,          255,          255};
                q[3] = (kj_v2d){
                    (int16_t)sx1, (int16_t)sy1, gu[j + 1][i + 1], gv[j + 1][i + 1], 255, 255,
                    255,          255};
                ++n;
            }
        }
        kj_gpu_quads_reset_to(first + n);
        out->first = first;
        out->count = n;
        return true;
    }
    return false;
}

bool kj_g2d_bitmap_bg(const kj_g2d_span *c, int bg, const kj_bitmap_bg_info *info,
                      kj_g2d_bitmap_draw *out) {
    const uint8_t *src = c->bg_vram + info->base_ofs;
    const uint32_t src_len = info->bytes;
    C3D_Tex *tex = NULL;
    bool changed = false;
    bool capture = false;

    memset(out, 0, sizeof(*out));
    kj_vram_watch_add(c->bg_vram, c->bg_vram_size);
    if (info->direct) {
        uint8_t bank = 0;
        uint32_t bank_ofs = 0;
        if (c->engine == 0 &&
            kj_capture_bg_bank(info->base_ofs, info->bytes, c->in->banks, &bank, &bank_ofs)) {
            tex = kj_capture_texture(bank, bank_ofs, true, info->width, info->height);
            capture = tex != NULL;
        }
        if (tex == NULL) {
            tex = kj_bitmap_direct_tex(src, src_len, info->width, info->height, info->width,
                                       info->height, &changed);
        }
    } else {
        const uint8_t *ext =
            (c->dispcnt & (1u << 30)) ? kj_g2d_ext_bg_slot(c->in, c->engine, bg) : NULL;
        const uint16_t *pal = ext != NULL ? (const uint16_t *)(const void *)ext
                                          : kj_g2d_pltt_ptr(c->in->mem, c->engine, 0);
        bmp_entry *e = bmp_get(src, src_len, pal, info->width, info->height, info->width,
                               info->height, false, &changed);
        tex = e != NULL ? &e->tex : NULL;
    }
    if (tex == NULL) {
        return false;
    }
    out->tex = tex;
    out->wrap = info->wrap;
    out->changed = changed;
    out->capture = capture;
    if (!emit_bitmap_quads(c, bg, info, out)) {
        return false;
    }
    return true;
}

/* DS VRAM display mode (DISPCNT mode 2, engine A): the raw 256x192 direct
 * bitmap of the bank DISPCNT bits 18-19 name, from its capture texture when
 * fresh or the CPU upload otherwise. No windows, blending or BLDY apply;
 * master brightness does. */
void kj_g2d_vram_display_draw(kj_g2d_span *c, uint8_t bank) {
    const kj_target *t = c->target;
    C3D_Tex *tex = kj_bitmap_vram_display_tex(c->in, bank, NULL);

    kj_gpu_invalidate();
    C3D_FrameDrawOn(t->rt);
    if (c->view == NULL) {
        C3D_RenderTargetClear(t->rt, C3D_CLEAR_ALL, 0x000000FFu, 0);
    } else {
        kj_g2d_view_clear(c, 0xFF000000u, 0);
    }
    kj_gpu_use_program(KJ_PROGRAM_2D);
    kj_g2d_set_span_xform(c);
    if (c->view != NULL) {
        kj_gpu_scissor(t->width, c->view->clip_x0, c->view->clip_y0, c->view->clip_x1,
                       c->view->clip_y1);
    } else {
        kj_gpu_scissor_off();
    }
    if (tex == NULL) {
        kj_g2d_note_unsupported();
        static unsigned s_vram_logs;
        if (s_vram_logs++ < 4u) {
            kj_log("[vram display] bank %c image unavailable", (char)('A' + (int)bank));
        }
    }
    if (tex != NULL) {
        uint32_t first;
        kj_v2d *v = kj_gpu_quads_alloc(1, &first);
        if (v != NULL) {
            C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            kj_gpu_bind_texture_force(0, tex);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(),
                          1.0f / ((float)tex->width * 16.0f), -1.0f / ((float)tex->height * 16.0f),
                          0.0f, 1.0f);
            kj_gpu_tev_texture_modulate();
            kj_g2d_blend_off();
            C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
            C3D_AlphaTest(false, GPU_ALWAYS, 0);
            C3D_CullFace(GPU_CULL_NONE);
            C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
            v[0] = (kj_v2d){0, 0, 0, 0, 255, 255, 255, 255};
            v[1] = (kj_v2d){256, 0, 4096, 0, 255, 255, 255, 255};
            v[2] = (kj_v2d){0, 192, 0, 3072, 255, 255, 255, 255};
            v[3] = (kj_v2d){256, 192, 4096, 3072, 255, 255, 255, 255};
            kj_gpu_draw_quads(first, 1);
#ifndef HGSS_PROFILE_OFF
            ++kj_g2d_counters.draws;
#endif
        }
    }
    kj_g2d_master_brightness(c, r16(c->regs, 0x6C));
}
