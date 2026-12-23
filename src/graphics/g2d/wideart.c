/*
 * wideart.c: the wide art's pictures: the table and the texture.
 *
 * From Sinjoh (engine/graphics/g2d/wideart.c at 418dcf4, GPL-3.0, same
 * authors; kohjoh issue #14). This port added package-time blob validation
 * and a transactional loader; see below.
 *
 * The pictures are made at package time (tools/wideart/pack_wideart.py) and
 * come in as one blob: a header, a table of pictures (the layer's art key
 * and where each band is in the texture) and the texture itself, already in
 * the PICA's tile order. Nothing is decoded or converted here: the console
 * uploads the texture and draws the bands.
 */

#include "graphics/g2d/wideart.h"

#include "graphics/g2d/wideart_internal.h"

#include "diagnostics/log.h"

#include <3ds.h>
#include <stdlib.h>
#include <string.h>

/* The blob the build makes (bin2s). */
extern const unsigned char wideart_bin[];
extern const unsigned int wideart_bin_size;

#define BLOB_HEADER 16u
#define BLOB_RECORD 32u

static C3D_Tex s_tex;
static kj_wideart_pic *s_pics;
static uint32_t s_count;
static uint32_t s_tex_w, s_tex_h;
static bool s_ready;
static uint16_t rd16(const unsigned char *p, unsigned off) {
    return (uint16_t)(p[off] | (p[off + 1] << 8));
}

static uint32_t rd32(const unsigned char *p, unsigned off) {
    return (uint32_t)p[off] | ((uint32_t)p[off + 1] << 8) | ((uint32_t)p[off + 2] << 16) |
           ((uint32_t)p[off + 3] << 24);
}

/* Package-time blob validation. Every length and offset is checked before
 * arithmetic or a read; the packer's 32x192 bands and its power-of-two PICA
 * texture are the contract. */
#define BAND_W 32u
#define BAND_H 192u
#define TEX_MAX 1024u

static bool valid_header(const uint8_t *blob, size_t size, uint16_t *count, uint16_t *tex_w,
                         uint16_t *tex_h, uint16_t *data_h, size_t *table_off, size_t *pixels_off,
                         size_t *pixels_bytes) {
    if (blob == NULL || size < BLOB_HEADER || memcmp(blob, "SJWA", 4) != 0) {
        kj_log("[wide art] no pictures (the build made none)");
        return false;
    }
    const uint16_t version = rd16(blob, 4);
    if (version != 1) {
        kj_log("[wide art] blob version %u is not this build's", version);
        return false;
    }
    const uint16_t n = rd16(blob, 6);
    if (n == 0) {
        kj_log("[wide art] no pictures (wideart/ is empty): edge fills only");
        return false;
    }
    const uint16_t w = rd16(blob, 8);
    const uint16_t h = rd16(blob, 10);
    const uint16_t rows = rd16(blob, 12);
    /* The PICA texture is a power of two; bands are 32x192 tiles in it. */
    if (w < BAND_W * 2u || w > TEX_MAX || h == 0 || h > TEX_MAX || (w & (w - 1u)) != 0 ||
        (h & (h - 1u)) != 0 || (w % BAND_W) != 0 || rows == 0 || rows > h || (rows % BAND_H) != 0 ||
        rd16(blob, 14) != 0) {
        kj_log("[wide art] bad texture size %lux%lu (%lu rows of pictures)", (unsigned long)w,
               (unsigned long)h, (unsigned long)rows);
        return false;
    }
    /* count is uint16_t, so count * 32 + 16 cannot overflow even a 32-bit
     * size_t; the pixel-length guard below handles the larger product. */
    const size_t table = BLOB_HEADER + (size_t)n * BLOB_RECORD;
    const size_t bytes = (size_t)w * rows * 2u;
    if (bytes > SIZE_MAX - table || table + bytes > size) {
        kj_log("[wide art] blob is short (%lu bytes)", (unsigned long)size);
        return false;
    }
    const uint32_t bands = (w / BAND_W) * (rows / BAND_H);
    if (bands / 2u < n) { /* two bands per picture */
        return false;
    }
    *count = n;
    *tex_w = w;
    *tex_h = h;
    *data_h = rows;
    *table_off = BLOB_HEADER;
    *pixels_off = table;
    *pixels_bytes = bytes;
    return true;
}

static bool valid_records(const uint8_t *blob, size_t table_off, uint16_t count, uint16_t tex_w,
                          uint16_t data_h) {
    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t *r = blob + table_off + (size_t)i * BLOB_RECORD;
        const uint64_t key = (uint64_t)rd32(r, 0) | ((uint64_t)rd32(r, 4) << 32);
        const uint16_t flags = rd16(r, 12);
        const uint16_t lx = rd16(r, 14), ly = rd16(r, 16);
        const uint16_t rx = rd16(r, 18), ry = rd16(r, 20);
        if (key == 0 || (flags & ~(KJ_WIDE_ART_FULL | KJ_WIDE_ART_LOOP)) != 0 ||
            rd16(r, 22) != BAND_W || rd16(r, 24) != BAND_H || (lx % BAND_W) != 0 ||
            (rx % BAND_W) != 0 || (ly % BAND_H) != 0 || (ry % BAND_H) != 0 ||
            (uint32_t)lx + BAND_W > tex_w || (uint32_t)rx + BAND_W > tex_w ||
            (uint32_t)ly + BAND_H > data_h || (uint32_t)ry + BAND_H > data_h) {
            kj_log("[wide art] bad picture record %u", (unsigned)i);
            return false;
        }
        for (unsigned pad = 26u; pad < BLOB_RECORD; ++pad) {
            if (r[pad] != 0) {
                kj_log("[wide art] bad picture padding %u", (unsigned)i);
                return false;
            }
        }
    }
    return true;
}

/* On failure the module is left exactly as after kj_wideart_exit(): no
 * pictures (count 0) and no texture. Wide art is optional, so failure is not
 * fatal to the caller, and loading again with a valid blob is allowed. */
bool kj_wideart_load(const uint8_t *blob, size_t blob_size) {
    if (s_ready) {
        return true;
    }
    uint16_t count, tex_w, tex_h, data_h;
    size_t table_off, pixels_off, pixels_bytes;
    if (!valid_header(blob, blob_size, &count, &tex_w, &tex_h, &data_h, &table_off, &pixels_off,
                      &pixels_bytes) ||
        !valid_records(blob, table_off, count, tex_w, data_h)) {
        return false;
    }

    /* Allocate the table first: a texture failure then needs only free(). */
    kj_wideart_pic *pics = malloc(sizeof(*pics) * count);
    if (pics == NULL) {
        kj_log("[wide art] out of memory for the picture table");
        return false;
    }
    bool tex_created = false;
    if (!C3D_TexInit(&s_tex, tex_w, tex_h, GPU_RGBA5551)) {
        kj_log("[wide art] cannot allocate the %lux%lu texture", (unsigned long)tex_w,
               (unsigned long)tex_h);
        goto fail;
    }
    tex_created = true;
    C3D_TexSetFilter(&s_tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    /* The blob's pixels are already in the PICA's tile order. */
    memset(s_tex.data, 0, (size_t)tex_w * tex_h * 2u);
    memcpy(s_tex.data, blob + pixels_off, pixels_bytes);
    C3D_TexFlush(&s_tex);

    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t *r = blob + table_off + (size_t)i * BLOB_RECORD;
        kj_wideart_pic *p = &pics[i];
        p->key = (uint64_t)rd32(r, 0) | ((uint64_t)rd32(r, 4) << 32);
        p->hofs = (int16_t)rd16(r, 8);
        p->vofs = (int16_t)rd16(r, 10);
        p->flags = rd16(r, 12);
        p->left_x = rd16(r, 14);
        p->left_y = rd16(r, 16);
        p->right_x = rd16(r, 18);
        p->right_y = rd16(r, 20);
        p->band_w = rd16(r, 22);
        p->band_h = rd16(r, 24);
    }

    /* Publish only after everything succeeded: no s_ variable is written on
     * a failure path, so a failed load cannot be observed as loaded. */
    s_pics = pics;
    s_count = count;
    s_tex_w = tex_w;
    s_tex_h = tex_h;
    s_ready = true;
    kj_log("[wide art] %lu pictures, a %lux%lu texture", (unsigned long)count, (unsigned long)tex_w,
           (unsigned long)tex_h);
    return true;

fail:
    if (tex_created) {
        C3D_TexDelete(&s_tex);
    }
    free(pics);
    return false;
}

bool kj_wideart_init(void) {
    return kj_wideart_load(wideart_bin, wideart_bin_size);
}

void kj_wideart_exit(void) {
    if (s_pics != NULL) {
        free(s_pics);
        s_pics = NULL;
    }
    s_count = 0;
    s_tex_w = 0;
    s_tex_h = 0;
    if (s_ready) {
        C3D_TexDelete(&s_tex);
        s_ready = false;
    }
}

const kj_wideart_pic *kj_wideart_find(uint64_t key) {
    if (key == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < s_count; ++i) {
        if (s_pics[i].key == key) {
            return &s_pics[i];
        }
    }
    return NULL;
}

/* How far apart two scrolls are, the shorter way round the map. */
static int wrapped(int a, int b, int period) {
    int d = ((a - b) % period + period) % period;

    return d >= period / 2 ? d - period : d;
}

const kj_wideart_pic *kj_wideart_find_near(uint64_t key, int cur_h, int cur_v, int period_h,
                                           int period_v, int max_h, int max_v, int *dx_out) {
    const kj_wideart_pic *best = NULL;
    int best_dist = 0;

    if (key == 0 || s_count == 0 || period_h <= 0 || period_v <= 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < s_count; ++i) {
        if (s_pics[i].key != key) {
            continue;
        }
        const int dx = wrapped(cur_h, s_pics[i].hofs, period_h);
        const int dy = wrapped(cur_v, s_pics[i].vofs, period_v);
        if (max_h > 0 && (dx >= max_h || dx <= -max_h)) {
            continue;
        }
        if (max_v > 0 && (dy >= max_v || dy <= -max_v)) {
            continue;
        }
        const int dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        if (best == NULL || dist < best_dist) {
            best = &s_pics[i];
            best_dist = dist;
            if (dx_out != NULL) {
                *dx_out = dx;
            }
        }
    }
    return best;
}

C3D_Tex *kj_wideart_texture(void) {
    return s_ready ? &s_tex : NULL;
}

uint32_t kj_wideart_texture_width(void) {
    return s_tex_w;
}

uint32_t kj_wideart_texture_height(void) {
    return s_tex_h;
}

uint32_t kj_wideart_count(void) {
    return s_count;
}
