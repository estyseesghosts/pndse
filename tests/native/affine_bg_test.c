/*
 * affine_bg_test.c: differential test of kj_g2d_affine_bg corner reuse.
 *
 * The reference below is the original corner loop: every emitted tile
 * rounds all four corners. The production function shares the left corners
 * with the previous emitted tile on the same row. Inputs cover 16-bit map
 * entries with flips, skipped (blank and atlas-full) tiles, wrapping with
 * negative tile coordinates, clamped bounds, and fractional/rotated
 * transforms. Vertices must match exactly and the call counter proves the
 * lroundf saving.
 */
#include "graphics/g2d/g2d_internal.h"

#include "graphics/resources/atlas.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAX_QUADS 4096u
#define BG_VRAM_SIZE 0x80000u
#define CHAR_BASE 0x10000u
#define TILES 32

kj_g2d_stats kj_g2d_counters;

static unsigned long long s_lround_calls;

extern long __real_lroundf(float);
long __wrap_lroundf(float x) {
    ++s_lround_calls;
    return __real_lroundf(x);
}

void kj_palette_check(kj_palette *p) {
    (void)p;
}

void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    (void)slots;
    (void)count;
    (void)palettes;
}

kj_v2d *kj_gpu_quads_alloc(uint32_t quads, uint32_t *first) {
    (void)quads;
    (void)first;
    return NULL;
}

void kj_gpu_quads_reset_to(uint32_t used) {
    (void)used;
}

int kj_layout_obj_dx(const kj_layout_row *rows, uint32_t n, int cx, int cy) {
    (void)rows;
    (void)n;
    (void)cx;
    (void)cy;
    return 0;
}

/* Tile 0 is blank, tile 63 marks an atlas-full tile, all other tiles are
 * opaque. The slot depends on the VRAM offset so texcoords vary by tile. */
kj_tile_ref kj_atlas_tile(uint32_t source, const uint8_t *tile, uint32_t offset, bool bpp8,
                          kj_palette *pal, uint32_t pal_id) {
    (void)source;
    (void)bpp8;
    (void)pal;
    (void)pal_id;
    kj_tile_ref ref = {(uint16_t)(offset / 64u + 1u), 0, 1};
    if (tile[0] == 0x5A && tile[1] == 0xA5) {
        ref.valid = 0;
        return ref;
    }
    bool blank = true;
    for (unsigned i = 0; i < 64u; ++i) {
        blank = blank && tile[i] == 0;
    }
    ref.transparent = blank;
    return ref;
}

static uint8_t s_regs[KJ_LINE_REG_BYTES];
static uint8_t s_bg_vram[BG_VRAM_SIZE];
static _Alignas(4) uint8_t s_pltt[0x800];
static kj_v2d s_opt[MAX_QUADS * 4u];
static kj_v2d s_ref[MAX_QUADS * 4u];

typedef struct {
    uint32_t emitted, skipped, shared, hflips, vflips;
    uint64_t calls;
    int min_tx, max_tx, min_ty, max_ty;
} ref_stats;

static void write16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void write32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static long ref_round(float x, uint64_t *calls) {
    ++*calls;
    return __real_lroundf(x);
}

static uint32_t reference_affine_bg(const kj_g2d_span *c, int bg, bool ext16, kj_v2d *out,
                                    uint32_t cap, ref_stats *st) {
    const unsigned base = bg == 2 ? 0x20 : 0x30;
    const uint16_t cnt = r16(c->regs, 0x08 + 2 * bg);
    const float pa = (int16_t)r16(c->regs, base + 0) / 256.0f;
    const float pb = (int16_t)r16(c->regs, base + 2) / 256.0f;
    const float pc = (int16_t)r16(c->regs, base + 4) / 256.0f;
    const float pd = (int16_t)r16(c->regs, base + 6) / 256.0f;
    int32_t rx = (int32_t)(r32(c->regs, base + 8) << 4) >> 4;
    int32_t ry = (int32_t)(r32(c->regs, base + 12) << 4) >> 4;
    const float ox = rx / 256.0f, oy = ry / 256.0f;
    const int size = 128 << (cnt >> 14);
    const bool wrap = (cnt & 0x2000) != 0;
    uint32_t char_base = ((cnt >> 2) & 15u) * 0x4000u;
    uint32_t scr_base = ((cnt >> 8) & 31u) * 0x800u;
    if (c->engine == 0) {
        char_base += ((c->dispcnt >> 24) & 7u) * 0x10000u;
        scr_base += ((c->dispcnt >> 27) & 7u) * 0x10000u;
    }
    const uint32_t mask = c->bg_vram_size - 1u;
    const float det = pa * pd - pb * pc;
    memset(st, 0, sizeof(*st));
    st->min_tx = st->min_ty = INT_MAX;
    st->max_tx = st->max_ty = INT_MIN;
    if (fabsf(det) < 1e-6f) {
        return 0;
    }
    const float ia = pd / det, ib = -pb / det, ic = -pc / det, id = pa / det;
    float tminx = 1e9f, tmaxx = -1e9f, tminy = 1e9f, tmaxy = -1e9f;
    const float cx[4] = {0, 256, 0, 256};
    const float cy[4] = {(float)c->y0, (float)c->y0, (float)c->y1, (float)c->y1};
    for (int i = 0; i < 4; ++i) {
        const float tx = ox + pa * cx[i] + pb * cy[i];
        const float ty = oy + pc * cx[i] + pd * cy[i];
        tminx = fminf(tminx, tx);
        tmaxx = fmaxf(tmaxx, tx);
        tminy = fminf(tminy, ty);
        tmaxy = fmaxf(tmaxy, ty);
    }
    int tx0 = (int)floorf(tminx / 8.0f) - 1, tx1 = (int)floorf(tmaxx / 8.0f) + 1;
    int ty0 = (int)floorf(tminy / 8.0f) - 1, ty1 = (int)floorf(tmaxy / 8.0f) + 1;
    const int tiles = size / 8;
    if (!wrap) {
        if (tx0 < 0) {
            tx0 = 0;
        }
        if (ty0 < 0) {
            ty0 = 0;
        }
        if (tx1 > tiles - 1) {
            tx1 = tiles - 1;
        }
        if (ty1 > tiles - 1) {
            ty1 = tiles - 1;
        }
    }
    if (tx1 < tx0 || ty1 < ty0) {
        return 0;
    }
    uint32_t n = (uint32_t)((tx1 - tx0 + 1) * (ty1 - ty0 + 1));
    if (n > 8192u || n > cap) {
        return 0;
    }
    kj_palette dummy = {0};
    uint32_t count = 0;
    for (int ty = ty0; ty <= ty1; ++ty) {
        bool have_prev = false;
        float prev_right_px = 0;
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int mtx = ((tx % tiles) + tiles) % tiles;
            const int mty = ((ty % tiles) + tiles) % tiles;
            uint32_t tile;
            bool hf = false, vf = false;
            if (ext16) {
                const uint32_t a = (scr_base + (uint32_t)(mty * tiles + mtx) * 2u) & mask;
                const uint16_t e = (uint16_t)(c->bg_vram[a] | (c->bg_vram[a + 1] << 8));
                tile = e & 0x3FFu;
                hf = (e >> 10) & 1;
                vf = (e >> 11) & 1;
            } else {
                tile = c->bg_vram[(scr_base + (uint32_t)(mty * tiles + mtx)) & mask];
            }
            const uint32_t toff = (char_base + tile * 64u) & mask;
            const kj_tile_ref t = kj_atlas_tile((uint32_t)(c->engine * 2), c->bg_vram + toff,
                                                toff, true, &dummy, 0);
            if (!t.valid || t.transparent) {
                ++st->skipped;
                have_prev = false;
                continue;
            }
            kj_v2d *v = out + count * 4u;
            int16_t u0, v0, u1, v1;
            kj_atlas_slot_uv(t.slot, &u0, &v0, &u1, &v1);
            if (hf) {
                const int16_t s = u0;
                u0 = u1;
                u1 = s;
            }
            if (vf) {
                const int16_t s = v0;
                v0 = v1;
                v1 = s;
            }
            const float px[4] = {tx * 8.0f, tx * 8.0f + 8, tx * 8.0f, tx * 8.0f + 8};
            const float py[4] = {ty * 8.0f, ty * 8.0f, ty * 8.0f + 8, ty * 8.0f + 8};
            const int16_t uu[4] = {u0, u1, u0, u1}, vv[4] = {v0, v0, v1, v1};
            if (have_prev && prev_right_px == px[0]) {
                ++st->shared;
            }
            for (int k = 0; k < 4; ++k) {
                const float dx = px[k] - ox, dy = py[k] - oy;
                v[k].x = (int16_t)ref_round(ia * dx + ib * dy, &st->calls);
                v[k].y = (int16_t)ref_round(ic * dx + id * dy, &st->calls);
                v[k].u = uu[k];
                v[k].v = vv[k];
                v[k].r = v[k].g = v[k].b = v[k].a = 255;
            }
            ++st->emitted;
            if (hf) {
                ++st->hflips;
            }
            if (vf) {
                ++st->vflips;
            }
            if (tx < st->min_tx) {
                st->min_tx = tx;
            }
            if (tx > st->max_tx) {
                st->max_tx = tx;
            }
            if (ty < st->min_ty) {
                st->min_ty = ty;
            }
            if (ty > st->max_ty) {
                st->max_ty = ty;
            }
            prev_right_px = px[1];
            have_prev = true;
            ++count;
        }
    }
    return count;
}

static void build_map(bool ext16, unsigned seed) {
    memset(s_bg_vram, 0, 0x2000);
    memset(s_bg_vram + CHAR_BASE, 0, 64u * 64u);
    for (unsigned t = 1; t <= 20; ++t) {
        memset(s_bg_vram + CHAR_BASE + t * 64u, (int)(0x10u + t), 64u);
    }
    s_bg_vram[CHAR_BASE + 63u * 64u + 0] = 0x5A;
    s_bg_vram[CHAR_BASE + 63u * 64u + 1] = 0xA5;
    for (int mty = 0; mty < TILES; ++mty) {
        for (int mtx = 0; mtx < TILES; ++mtx) {
            uint16_t tile;
            if ((mtx * 3 + mty * 5 + (int)seed) % 7 == 0) {
                tile = 0;
            } else if ((mtx + mty * 2 + (int)seed) % 11 == 0) {
                tile = 63;
            } else {
                tile = (uint16_t)(1 + ((mtx + mty * 3 + (int)seed) % 20));
            }
            if (ext16) {
                const bool hf = ((mtx + mty + (int)seed) & 1) != 0;
                const bool vf = ((mty * 3 + mtx + (int)seed) & 2) != 0;
                tile |= (uint16_t)((hf ? 0x400u : 0u) | (vf ? 0x800u : 0u));
                write16(s_bg_vram + (mty * TILES + mtx) * 2, tile);
            } else {
                s_bg_vram[mty * TILES + mtx] = (uint8_t)tile;
            }
        }
    }
}

static void check_case(const char *name, int16_t pa, int16_t pb, int16_t pc, int16_t pd,
                       int32_t rx, int32_t ry, bool wrap, bool ext16, unsigned seed,
                       bool want_flips, bool want_negative_tiles) {
    const int bg = 2;
    const unsigned base = 0x20;
    memset(s_regs, 0, sizeof(s_regs));
    write16(s_regs + 0x08 + 2 * bg, (uint16_t)(0x4000u | (wrap ? 0x2000u : 0u) | (4u << 2)));
    write16(s_regs + base + 0, (uint16_t)pa);
    write16(s_regs + base + 2, (uint16_t)pb);
    write16(s_regs + base + 4, (uint16_t)pc);
    write16(s_regs + base + 6, (uint16_t)pd);
    write32(s_regs + base + 8, (uint32_t)rx);
    write32(s_regs + base + 12, (uint32_t)ry);
    build_map(ext16, seed);

    kj_ds_memory mem = {0};
    mem.pltt = s_pltt;
    kj_frame_input input = {0};
    input.mem = &mem;
    kj_g2d_span span = {0};
    span.in = &input;
    span.engine = 0;
    span.regs = s_regs;
    span.bg_vram = s_bg_vram;
    span.bg_vram_size = BG_VRAM_SIZE;
    span.dispcnt = 0;
    span.y0 = 0;
    span.y1 = 192;

    ref_stats st;
    const uint32_t ref_count = reference_affine_bg(&span, bg, ext16, s_ref, MAX_QUADS, &st);
    s_lround_calls = 0;
    kj_g2d_run run = {.v = s_opt, .cap = MAX_QUADS, .ext = true};
    const uint32_t opt_count = kj_g2d_affine_bg(&span, bg, ext16, &run);
    assert(opt_count == run.count && opt_count == ref_count);
    assert(st.emitted > 0 && st.skipped > 0 && st.shared > 0);
    assert(st.calls == 8ull * st.emitted);
    const uint64_t saved = st.calls - s_lround_calls;
    assert(saved == 4ull * st.shared);
    assert(st.calls == s_lround_calls + saved);
    if (want_flips) {
        assert(st.hflips > 0 && st.vflips > 0);
    }
    if (want_negative_tiles) {
        assert(st.min_tx < 0 && st.min_ty < 0);
    }
    int negatives = 0;
    for (uint32_t q = 0; q < opt_count; ++q) {
        for (int k = 0; k < 4; ++k) {
            const kj_v2d *a = &s_ref[q * 4u + (uint32_t)k];
            const kj_v2d *b = &s_opt[q * 4u + (uint32_t)k];
            if (a->x != b->x || a->y != b->y || a->u != b->u || a->v != b->v || a->r != b->r ||
                a->g != b->g || a->b != b->b || a->a != b->a) {
                printf("FAIL %s quad %u corner %d: ref (%d,%d,%d,%d) opt (%d,%d,%d,%d)\n", name,
                       q, k, a->x, a->y, a->u, a->v, b->x, b->y, b->u, b->v);
                assert(0);
            }
            if (b->x < 0 || b->y < 0) {
                ++negatives;
            }
        }
    }
    assert(opt_count > 0);
    printf("%s: %u quads, %u skipped, %u adjacent, flips %u/%u, tx %d..%d ty %d..%d, "
           "neg %d, lroundf %llu -> %llu (saved %llu)\n",
           name, opt_count, st.skipped, st.shared, st.hflips, st.vflips, st.min_tx, st.max_tx,
           st.min_ty, st.max_ty, negatives, (unsigned long long)st.calls,
           s_lround_calls, (unsigned long long)saved);
}

int main(void) {
    check_case("identity clamped", 0x0100, 0, 0, 0x0100, 0x0100, 0x0180, false, false, 1, false,
               false);
    check_case("wrapped negative", 0x0100, 0, 0, 0x0100, -0x0100, -0x0180, true, true, 2, true,
               true);
    check_case("rotated fractional wrapped", 0x00C0, -0x0080, 0x0040, 0x00D0, 0x0135, -0x0073,
               true, true, 3, true, false);
    check_case("clamped rotated ext16", 0x0100, 0x0040, -0x0040, 0x0100, 0x007B, 0x00E3, false,
               true, 4, true, false);
    puts("PASS affine BG corner reuse: exact vertices and lroundf call savings");
    return 0;
}
