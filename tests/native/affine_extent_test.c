/*
 * affine_extent_test.c: host tests for the affine extent and 8192-quad cache.
 *
 * Compiles the production g2d_layers.c, g2d_retained.c and kj_bytes.c against
 * small stubs, plus affine_general_ref.c (the same decoder with general-only
 * bounds under ref_* names). Checks that the shared extent calculation and the
 * emitted vertices match the general reference on shifted, rotated, wrapped,
 * clamped and 16-bit map cases, and that a battle-sized zoomed backdrop fits
 * the 8192-quad retained buffer rather than overflowing it.
 */
#include "graphics/g2d/g2d_internal.h"

#include "graphics/resources/atlas.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(KJ_G2D_CACHE_QUADS == 8192u, "the affine retained buffer must cover 8192 quads");

kj_g2d_stats kj_g2d_counters;
static size_t s_linear_bytes;

void *linearAlloc(size_t n) {
    s_linear_bytes += n;
    return malloc(n);
}

void linearFree(void *p) {
    free(p);
}

void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

int kj_layout_obj_dx(const kj_layout_row *rows, uint32_t n, int cx, int cy) {
    (void)rows;
    (void)n;
    (void)cx;
    (void)cy;
    return 0;
}

kj_v2d *kj_gpu_quads_alloc(uint32_t count, uint32_t *first) {
    static kj_v2d arena[8192 * 4u];
    assert(count <= sizeof(arena) / sizeof(arena[0]));
    *first = 0;
    return arena;
}

void kj_gpu_quads_reset_to(uint32_t first) {
    (void)first;
}

void kj_palette_check(kj_palette *p) {
    for (unsigned i = 0; i < p->count; ++i) {
        p->converted[i] = p->colors[i];
    }
}

kj_tile_ref kj_atlas_tile(uint32_t source, const uint8_t *tile, uint32_t off, bool bpp8,
                          kj_palette *pal, uint32_t id) {
    const size_t n = bpp8 ? 64u : 32u;
    unsigned any = 0;
    for (size_t i = 0; i < n; ++i) {
        any |= tile[i];
    }
    assert(pal != NULL);
    (void)source;
    return (kj_tile_ref){(uint16_t)((off / 64u + (id & 15u) * 1024u) % 16384u),
                         (uint8_t)(any == 0), 1};
}

void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    (void)slots;
    (void)count;
    (void)palettes;
}

extern bool ref_kj_g2d_affine_extent_for(const kj_g2d_span *c, int bg, bool ext16,
                                         kj_g2d_affine_extent *out);
extern uint32_t ref_kj_g2d_affine_bg(const kj_g2d_span *c, int bg, bool ext16, kj_g2d_run *out);

static uint8_t s_vram[0x80000], s_io[0x1000];
static uint16_t s_pal[512];
static uint8_t s_regs[KJ_LINE_REG_BYTES];
static kj_ds_memory s_mem;
static kj_frame_input s_in;
static kj_target s_target;
static kj_g2d_span s_span;

static void init_scene(void) {
    memset(s_vram, 0, sizeof(s_vram));
    memset(s_io, 0, sizeof(s_io));
    memset(s_pal, 0, sizeof(s_pal));
    memset(s_regs, 0, sizeof(s_regs));
    memset(&s_mem, 0, sizeof(s_mem));
    memset(&s_in, 0, sizeof(s_in));
    memset(&s_target, 0, sizeof(s_target));
    memset(&s_span, 0, sizeof(s_span));
    memset(kj_g2d_bg_cache, 0, sizeof(kj_g2d_bg_cache));
    memset(kj_g2d_obj_cache, 0, sizeof(kj_g2d_obj_cache));
    kj_g2d_layers_reset();
    memset(&kj_g2d_counters, 0, sizeof(kj_g2d_counters));

    s_mem.bg_vram_a = s_vram;
    s_mem.pltt = (uint8_t *)s_pal;
    s_mem.io = s_io;
    s_in.mem = &s_mem;
    s_target.width = 320;
    s_target.height = 240;
    s_target.scale = 1.0f;
    s_target.offset_x = 0.0f;

    s_span.in = &s_in;
    s_span.target = &s_target;
    s_span.screen = KJ_SCREEN_BOTTOM;
    s_span.engine = 0;
    s_span.regs = s_regs;
    s_span.dispcnt = 1u | (1u << 11); /* mode 1, BG3 on */
    s_span.bg_vram = s_vram;
    s_span.bg_vram_size = sizeof(s_vram);
    s_span.obj_vram = s_vram;
    s_span.obj_vram_size = sizeof(s_vram);
    s_span.y0 = 0;
    s_span.y1 = 192;
}

static void set_affine(int bg, int16_t pa, int16_t pb, int16_t pc, int16_t pd, int sx, int sy,
                       uint16_t cnt) {
    const unsigned base = bg == 2 ? 0x20 : 0x30;
    s_regs[0x08 + 2 * bg] = (uint8_t)(cnt & 0xFF);
    s_regs[0x09 + 2 * bg] = (uint8_t)(cnt >> 8);
    s_regs[base + 0] = (uint8_t)pa;
    s_regs[base + 1] = (uint8_t)(pa >> 8);
    s_regs[base + 2] = (uint8_t)pb;
    s_regs[base + 3] = (uint8_t)(pb >> 8);
    s_regs[base + 4] = (uint8_t)pc;
    s_regs[base + 5] = (uint8_t)(pc >> 8);
    s_regs[base + 6] = (uint8_t)pd;
    s_regs[base + 7] = (uint8_t)(pd >> 8);
    const uint32_t rx = (uint32_t)(sx * 256) & 0x0FFFFFFFu;
    const uint32_t ry = (uint32_t)(sy * 256) & 0x0FFFFFFFu;
    memcpy(s_regs + base + 8, &rx, 4);
    memcpy(s_regs + base + 12, &ry, 4);
}

static void fill_map(uint16_t entry, uint16_t cnt, bool ext16) {
    const uint32_t scr = ((cnt >> 8) & 31u) * 0x800u;
    const uint32_t tiles = (128u << (cnt >> 14)) / 8u;
    for (uint32_t i = 0; i < tiles * tiles; ++i) {
        if (ext16) {
            s_vram[(scr + i * 2u) & (sizeof(s_vram) - 1u)] = (uint8_t)entry;
            s_vram[(scr + i * 2u + 1u) & (sizeof(s_vram) - 1u)] = (uint8_t)(entry >> 8);
        } else {
            s_vram[(scr + i) & (sizeof(s_vram) - 1u)] = (uint8_t)entry;
        }
    }
}

static void fill_tile(uint8_t tile, uint8_t value) {
    memset(s_vram + tile * 64u, value, 64u);
}

static void compare_extent_and_quads(const char *name) {
    kj_g2d_affine_extent e, re;
    const bool ext16 = (s_span.dispcnt & (1u << 31)) != 0;
    const bool ok = kj_g2d_affine_extent_for(&s_span, 3, ext16, &e);
    const bool rok = ref_kj_g2d_affine_extent_for(&s_span, 3, ext16, &re);
    assert(ok == rok);
    if (!ok) {
        return;
    }
    assert(e.tx0 == re.tx0 && e.tx1 == re.tx1 && e.ty0 == re.ty0 && e.ty1 == re.ty1);
    assert(e.tiles == re.tiles && e.map_off == re.map_off && e.map_len == re.map_len);
    assert(e.map_fits == re.map_fits && e.char_base == re.char_base && e.scr_base == re.scr_base);
    assert(e.map_fits == (e.map_len <= KJ_G2D_MAP_MAX) && e.map_len <= s_span.bg_vram_size);

    static kj_v2d prod_q[8192 * 4u], ref_q[8192 * 4u];
    kj_g2d_run a = {.v = prod_q, .cap = KJ_G2D_CACHE_QUADS, .slots = NULL};
    kj_g2d_run b = {.v = ref_q, .cap = KJ_G2D_CACHE_QUADS, .slots = NULL};
    const uint32_t na = kj_g2d_affine_bg(&s_span, 3, ext16, &a);
    const uint32_t nb = ref_kj_g2d_affine_bg(&s_span, 3, ext16, &b);
    if (na != nb || memcmp(prod_q, ref_q, na * 4u * sizeof(kj_v2d)) != 0) {
        fprintf(stderr, "FAIL %s: %lu vs %lu quads\n", name, (unsigned long)na,
                (unsigned long)nb);
        assert(false);
    }
    assert(!a.incomplete);
}

static void test_extent_cases(void) {
    const uint16_t cnts[] = {0x0000u, 0x2000u, 0x4000u, 0x6000u, 0x8000u, 0xA000u, 0xC000u,
                             0xE000u};
    const struct {
        int16_t pa, pb, pc, pd;
    } mats[] = {
        {0x0100, 0, 0, 0x0100},
        {0x00C0, -0x0080, 0x0040, 0x00D0},
        {0x0200, 0, 0, 0x0200},
        {0x0080, 0x0020, -0x0040, 0x0100},
    };
    const int scrolls[] = {0, 1, -1, 7, -7, 128, -128, 256, 2048};
    unsigned cases = 0;

    for (unsigned c = 0; c < sizeof(cnts) / sizeof(cnts[0]); ++c) {
        for (unsigned m = 0; m < sizeof(mats) / sizeof(mats[0]); ++m) {
            for (unsigned s = 0; s < sizeof(scrolls) / sizeof(scrolls[0]); ++s) {
                for (int ext16 = 0; ext16 < 2; ++ext16) {
                    init_scene();
                    const uint16_t cnt = (uint16_t)(cnts[c] | (3u << 8));
                    set_affine(3, mats[m].pa, mats[m].pb, mats[m].pc, mats[m].pd, scrolls[s],
                               -scrolls[(s + 3) % (sizeof(scrolls) / sizeof(scrolls[0]))], cnt);
                    fill_map((uint16_t)(17u | (ext16 ? 0x1000u : 0u)), cnt, ext16 != 0);
                    fill_tile(17, 1);
                    if (ext16) {
                        s_span.dispcnt |= 1u << 31;
                        s_in.banks[4].enabled = 1;
                        s_in.banks[4].mst = 4;
                    }
                    compare_extent_and_quads("extent case");
                    ++cases;
                }
            }
        }
    }
    printf("extent: %u cases match the general reference and the map snapshot fits\n", cases);
}

/* HW-C Dec 27: a wrapped 512x512 affine layer under a 2x zoom-out matrix
 * spans 67x51 tiles = 3417 quads, past the old 2304-quad cap. */
static void test_battle_sized_extent(void) {
    init_scene();
    const uint16_t cnt = 0xA000u | (3u << 8); /* 512x512 wrap, scr base 3 */
    set_affine(3, 0x0200, 0, 0, 0x0200, 0, 0, cnt);
    fill_map(17, cnt, false);
    fill_tile(17, 1);

    kj_g2d_affine_extent e;
    assert(kj_g2d_affine_extent_for(&s_span, 3, false, &e));
    assert(e.tx1 - e.tx0 + 1 == 67 && e.ty1 - e.ty0 + 1 == 51);
    assert((uint32_t)(e.tx1 - e.tx0 + 1) * (uint32_t)(e.ty1 - e.ty0 + 1) == 3417u);
    assert(e.map_fits);

    static kj_v2d quads[8192 * 4u];
    kj_g2d_run r = {.v = quads, .cap = 2304u, .ext = true};
    assert(kj_g2d_affine_bg(&s_span, 3, false, &r) == 2304u);
    assert(r.incomplete); /* the old 2304-quad buffer overflowed */

    r = (kj_g2d_run){.v = quads, .cap = KJ_G2D_CACHE_QUADS, .ext = true};
    const uint32_t count = kj_g2d_affine_bg(&s_span, 3, false, &r);
    assert(count == 3417u && !r.incomplete);
    compare_extent_and_quads("battle-sized");
    printf("battle extent: 3417 quads fit 8192 (would overflow 2304)\n");
}

static void test_capacity_and_rejection(void) {
    init_scene();
    kj_g2d_layer_cache lc;
    memset(&lc, 0, sizeof(lc));
    const size_t before = s_linear_bytes;
    assert(kj_g2d_cache_alloc(&lc));
    assert(s_linear_bytes - before == KJ_G2D_CACHE_QUADS * 4u * sizeof(kj_v2d));
    kj_g2d_layer_cache_reset(&lc);

    /* An 8x zoom-in on 1024x1024 wrap needs more than 8192 quads. */
    const uint16_t cnt = 0xE000u | (3u << 8);
    set_affine(3, 0x0800, 0, 0, 0x0800, 0, 0, cnt);
    kj_g2d_affine_extent e;
    assert(!kj_g2d_affine_extent_for(&s_span, 3, false, &e));
    assert(kj_g2d_counters.unsupported_modes == 1u);
    printf("capacity: retained allocation is 8192 quads; oversized extents are rejected\n");
}

int main(void) {
    test_extent_cases();
    test_battle_sized_extent();
    test_capacity_and_rejection();
    puts("PASS affine extent: shared coverage, exact vertices and 8192-quad capacity");
    return 0;
}
