/*
 * Host tests for affine BG retention and the shifted (identity-matrix) fast
 * path, compiled against the real g2d.c / g2d_layers.c / g2d_retained.c.
 * The fake atlas exposes a generation knob to simulate eviction, and
 * affine_general_ref.c supplies the unshifted decoder from the same source.
 */
#include "graphics/g2d/g2d_internal.h"
#include "graphics/g2d/wideart.h"
#include "graphics/resources/atlas.h"
#include "diagnostics/perf.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* --------------------------------------------------------------- stubs */

void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

void kj_log(const char *fmt, ...) {
    (void)fmt;
}

int kj_layout_obj_dx(const kj_layout_row *rows, uint32_t n, int cx, int cy) {
    (void)rows;
    (void)n;
    (void)cx;
    (void)cy;
    return 0;
}

uint64_t kj_perf_now(void) {
    return 0;
}

void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks) {
    (void)stage;
    (void)ticks;
}

uint32_t kj_perf_counts[KJ_COUNT_COUNT];

const kj_side_rule *kj_side_rules(uint32_t *count) {
    *count = 0;
    return NULL;
}

uint32_t kj_script_debug(void) {
    return 0;
}

uint32_t kj_g2d_side_quads(const kj_g2d_span *c, int bg, const kj_side_rule *rule,
                           kj_g2d_run *out) {
    (void)c;
    (void)bg;
    (void)rule;
    (void)out;
    return 0;
}

kj_v2d *kj_gpu_quads_alloc(uint32_t count, uint32_t *first) {
    static kj_v2d arena[16384];
    assert(count <= sizeof(arena) / sizeof(arena[0]));
    *first = 0;
    return arena;
}

void kj_gpu_quads_reset_to(uint32_t first) {
    (void)first;
}

void kj_bitmap_bg_decode(uint16_t cnt, int mode, int bg, int engine, uint32_t vram_size,
                         kj_bitmap_bg_info *info) {
    (void)cnt;
    (void)mode;
    (void)bg;
    (void)engine;
    (void)vram_size;
    memset(info, 0, sizeof(*info));
}

bool kj_g2d_bitmap_bg(const kj_g2d_span *c, int bg, const kj_bitmap_bg_info *info,
                      kj_g2d_bitmap_draw *out) {
    (void)c;
    (void)bg;
    (void)info;
    (void)out;
    return false;
}

uint32_t kj_wideart_count(void) {
    return 0;
}

const kj_wideart_pic *kj_wideart_find(uint64_t key) {
    (void)key;
    return NULL;
}

const kj_wideart_pic *kj_wideart_find_near(uint64_t key, int hofs, int vofs, int w, int h, int sw,
                                           int sh, int *dx) {
    (void)key;
    (void)hofs;
    (void)vofs;
    (void)w;
    (void)h;
    (void)sw;
    (void)sh;
    *dx = 0;
    return NULL;
}

uint32_t kj_gpu_quads_dropped(void) {
    return 0;
}

uint32_t ref_kj_g2d_affine_bg(const kj_g2d_span *c, int bg, bool ext16, kj_g2d_run *out);

static uint32_t s_atlas_gen;
static uint32_t s_recolors;

uint32_t atlas_generation_get(void) {
    return s_atlas_gen;
}

void atlas_generation_bump(void) {
    ++s_atlas_gen;
}

uint32_t atlas_recolors(void) {
    return s_recolors;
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
    return (kj_tile_ref){(uint16_t)((off / 64u + (id & 15u) * 1024u + s_atlas_gen * 7u) % 16384u),
                         (uint8_t)(any == 0), 1};
}

void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    (void)slots;
    (void)count;
    (void)palettes;
    ++s_recolors;
}

/* --------------------------------------------------------------- state */

static uint8_t s_vram[0x80000], s_lcdc[0x8000], s_io[0x1000];
static uint16_t s_pal[512];
static uint8_t s_regs[KJ_LINE_REG_BYTES];
static kj_ds_memory s_mem;
static kj_frame_input s_in;
static kj_target s_target;
static kj_g2d_view s_view;
static kj_g2d_span s_span;

static void init_scene(void) {
    memset(s_vram, 0, sizeof(s_vram));
    memset(s_lcdc, 0, sizeof(s_lcdc));
    memset(s_io, 0, sizeof(s_io));
    memset(s_pal, 0, sizeof(s_pal));
    memset(s_regs, 0, sizeof(s_regs));
    memset(&s_mem, 0, sizeof(s_mem));
    memset(&s_in, 0, sizeof(s_in));
    memset(&s_target, 0, sizeof(s_target));
    memset(&s_view, 0, sizeof(s_view));
    memset(&s_span, 0, sizeof(s_span));
    memset(kj_g2d_bg_cache, 0, sizeof(kj_g2d_bg_cache));
    memset(kj_g2d_obj_cache, 0, sizeof(kj_g2d_obj_cache));
    kj_g2d_layers_reset();
    kj_g2d_affine_reused = kj_g2d_affine_rebuilt = kj_g2d_affine_shifted = 0;
    memset(kj_g2d_affine_reason, 0, sizeof(kj_g2d_affine_reason));
    kj_g2d_atlas_generation = 0;
    s_atlas_gen = 0;
    s_recolors = 0;

    s_mem.bg_vram_a = s_vram;
    s_mem.pltt = (uint8_t *)s_pal;
    s_mem.io = s_io;
    s_mem.lcdc_vram = s_lcdc;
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

/* Set one affine BG to identity with scroll (sx, sy) in DS pixels. */
static void set_shifted(int bg, int sx, int sy, uint16_t cnt) {
    const unsigned base = bg == 2 ? 0x20 : 0x30;
    s_regs[0x08 + 2 * bg] = (uint8_t)(cnt & 0xFF);
    s_regs[0x09 + 2 * bg] = (uint8_t)(cnt >> 8);
    s_regs[base + 0] = 0;
    s_regs[base + 1] = 1; /* PA = 0x100 */
    s_regs[base + 2] = 0;
    s_regs[base + 3] = 0; /* PB = 0 */
    s_regs[base + 4] = 0;
    s_regs[base + 5] = 0; /* PC = 0 */
    s_regs[base + 6] = 0;
    s_regs[base + 7] = 1; /* PD = 0x100 */
    const uint32_t rx = (uint32_t)(sx * 256) & 0x0FFFFFFFu;
    const uint32_t ry = (uint32_t)(sy * 256) & 0x0FFFFFFFu;
    memcpy(s_regs + base + 8, &rx, 4);
    memcpy(s_regs + base + 12, &ry, 4);
}

static void fill_map(uint8_t tile, uint16_t cnt) {
    /* Screen base from BGCNT bits 8-12, engine A with DISPCNT base 0. */
    const uint32_t scr = ((cnt >> 8) & 31u) * 0x800u;
    const uint32_t tiles = (128u << (cnt >> 14)) / 8u;
    for (uint32_t i = 0; i < tiles * tiles; ++i) {
        s_vram[(scr + i) & (sizeof(s_vram) - 1u)] = tile;
    }
}

static void fill_tile(uint8_t tile, uint8_t value) {
    s_vram[tile * 64u] = value;
}

static kj_g2d_prepared s_pr;
static uint32_t s_rebuilt_delta;

static void build(bool retain) {
    const uint32_t before = kj_g2d_rebuilt_layers;
    kj_g2d_prepare_span(&s_span, 1u << 3, retain, &s_pr);
    s_rebuilt_delta = kj_g2d_rebuilt_layers - before;
}

static void expect_reuse(const char *what) {
    const uint32_t r = kj_g2d_affine_reused, b = kj_g2d_affine_rebuilt;
    if (r != 1 || b != 0 || s_rebuilt_delta != 0) {
        fprintf(stderr,
                "FAIL %s: expected 1 reuse, 0 rebuild, 0 layer rebuild; got %lu reused "
                "%lu rebuilt %lu layers\n",
                what, (unsigned long)r, (unsigned long)b, (unsigned long)s_rebuilt_delta);
        assert(false);
    }
    kj_g2d_affine_reused = kj_g2d_affine_rebuilt = 0;
    memset(kj_g2d_affine_reason, 0, sizeof(kj_g2d_affine_reason));
}

static void expect_rebuild(const char *what, int reason) {
    const uint32_t r = kj_g2d_affine_reused, b = kj_g2d_affine_rebuilt;
    if (r != 0 || b != 1 || s_rebuilt_delta != 1) {
        fprintf(stderr,
                "FAIL %s: expected 0 reuse, 1 rebuild, 1 layer rebuild; got %lu reused "
                "%lu rebuilt %lu layers\n",
                what, (unsigned long)r, (unsigned long)b, (unsigned long)s_rebuilt_delta);
        assert(false);
    }
    if (reason >= 0 && kj_g2d_affine_reason[reason] != 1) {
        fprintf(stderr, "FAIL %s: wrong rebuild reason (want %d)\n", what, reason);
        assert(false);
    }
    kj_g2d_affine_reused = kj_g2d_affine_rebuilt = 0;
    memset(kj_g2d_affine_reason, 0, sizeof(kj_g2d_affine_reason));
}

/* ------------------------------------------- (a) shifted vs general */

static void test_shifted_vertices(void) {
    const int sx[] = {0,    1,     -1,    7,      -7,     8,       -8,     127,
                      -127, 128,   -128,  256,    -256,   384,     -384,   2047,
                      2048, -2048, 65536, -65536, 123456, -123456, 524288, -524288};
    const uint16_t cnts[] = {
        0x0000u,          /* 128x128, no wrap */
        0x2000u,          /* 128x128, wrap */
        0x4000u,          /* 256x256, no wrap */
        0x6000u,          /* 256x256, wrap */
        0x8000u,          /* 512x512, no wrap */
        0xA000u,          /* 512x512, wrap */
        0xC000u,          /* 1024x1024, no wrap */
        0xE000u,          /* 1024x1024, wrap */
        0x0080u | 0x2000u /* 8bpp ext flag, wrap */
    };
    static kj_v2d shifted_q[8192], general_q[8192];
    unsigned cases = 0;

    for (unsigned c = 0; c < sizeof(cnts) / sizeof(cnts[0]); ++c) {
        for (unsigned i = 0; i < sizeof(sx) / sizeof(sx[0]); ++i) {
            for (int ext16 = 0; ext16 < 2; ++ext16) {
                init_scene();
                const uint16_t cnt = (uint16_t)(cnts[c] | ((6u + (c & 7u)) << 8));
                set_shifted(3, sx[i], sx[(i + 5) % (sizeof(sx) / sizeof(sx[0]))], cnt);
                fill_map(17, cnt);
                fill_tile(17, 1);
                s_span.dispcnt |= 1u << 30;
                if (ext16) {
                    s_in.banks[4].enabled = 1;
                    s_in.banks[4].mst = 4;
                    const uint32_t scr = ((cnt >> 8) & 31u) * 0x800u;
                    const uint32_t tiles = (128u << (cnt >> 14)) / 8u;
                    for (uint32_t k = 0; k < tiles * tiles; ++k) {
                        s_vram[(scr + k * 2u) & (sizeof(s_vram) - 1u)] = 17;
                    }
                }
                kj_g2d_run a = {0}, b = {0};
                a.v = shifted_q;
                a.cap = 8192;
                b.v = general_q;
                b.cap = 8192;
                const uint32_t na = kj_g2d_affine_bg(&s_span, 3, ext16 != 0, &a);
                const uint32_t nb = ref_kj_g2d_affine_bg(&s_span, 3, ext16 != 0, &b);
                if (na != nb || memcmp(shifted_q, general_q, na * 4u * sizeof(kj_v2d)) != 0) {
                    fprintf(stderr, "FAIL shifted vertices: cnt=%04x sx=%d ext16=%d (%lu vs %lu)\n",
                            cnt, sx[i], ext16, (unsigned long)na, (unsigned long)nb);
                    assert(false);
                }
                ++cases;
            }
        }
    }
    printf("shifted vs general: %u cases byte-identical\n", cases);
}

/* ------------------------------------------------- (b) retention reuse */

static const uint16_t BASE_CNT = 0x6000u | (3u << 8); /* 256x256 wrap, scr base 3 */

static void baseline(int bg, int sx, int sy) {
    init_scene();
    set_shifted(bg, sx, sy, BASE_CNT);
    fill_map(17, BASE_CNT);
    fill_tile(17, 1);
    s_span.dispcnt |= 1u << 30;
    s_in.banks[4].enabled = 1;
    s_in.banks[4].mst = 4;
}

static void test_reuse_and_invalidation(void) {
    baseline(3, 13, -9);
    build(true);
    expect_rebuild("first build", KJ_G2D_AFFINE_REBUILD_ATLAS);
    static kj_v2d first[4 * KJ_G2D_CACHE_QUADS];
    memcpy(first, kj_g2d_bg_cache[0][3].quads, kj_g2d_bg_cache[0][3].count * 4u * sizeof(kj_v2d));
    build(true);
    expect_reuse("same input");
    assert(memcmp(first, kj_g2d_bg_cache[0][3].quads,
                  kj_g2d_bg_cache[0][3].count * 4u * sizeof(kj_v2d)) == 0);
    printf("reuse: second identical picture reused with identical vertices\n");

    /* One map entry. */
    s_vram[3 * 0x800u + 5] = 18;
    build(true);
    expect_rebuild("map entry", KJ_G2D_AFFINE_REBUILD_MAP);
    s_vram[3 * 0x800u + 5] = 17;
    build(true);
    expect_rebuild("restore map", KJ_G2D_AFFINE_REBUILD_MAP);
    build(true);
    expect_reuse("reuse after map restore");

    /* One tile byte. */
    s_vram[17 * 64u + 3] = 2;
    build(true);
    expect_rebuild("tile byte", KJ_G2D_AFFINE_REBUILD_TILES);
    s_vram[17 * 64u + 3] = 1;
    build(true);
    expect_rebuild("restore tile", KJ_G2D_AFFINE_REBUILD_TILES);
    build(true);
    expect_reuse("reuse after tile restore");

    /* One palette colour: recolour path, reason palette. */
    const uint32_t rec0 = atlas_recolors();
    s_pal[10] = 0x7FFF;
    build(true);
    expect_rebuild("palette colour", KJ_G2D_AFFINE_REBUILD_PALETTE);
    assert(atlas_recolors() > rec0);
    s_pal[10] = 0;
    build(true);
    expect_rebuild("restore palette", KJ_G2D_AFFINE_REBUILD_PALETTE);
    build(true);
    expect_reuse("reuse after palette restore");

    /* Every transform value. */
    for (unsigned off = 0; off < 16; ++off) {
        const uint8_t old = s_regs[0x30 + off];
        s_regs[0x30 + off] = (uint8_t)(s_regs[0x30 + off] + 1u);
        build(true);
        expect_rebuild("transform register", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
        s_regs[0x30 + off] = old;
        build(true);
        expect_rebuild("restore transform", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
        build(true);
        expect_reuse("reuse after transform restore");
    }
    printf("invalidations: map, tile, palette, all 16 transform register bytes\n");

    /* BGCNT (size / wrap / base). */
    const uint16_t old_cnt = s_regs[0x0E] | (s_regs[0x0F] << 8);
    s_regs[0x0E] ^= 0x20; /* wrap bit */
    build(true);
    expect_rebuild("BGCNT wrap", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    s_regs[0x0E] = (uint8_t)old_cnt;
    s_regs[0x0F] = (uint8_t)(old_cnt >> 8);
    build(true);
    expect_rebuild("restore BGCNT", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    build(true);
    expect_reuse("reuse after BGCNT restore");

    /* View and world-view scale/offset (view signature in the key). */
    s_view.sx = 1.25f;
    s_view.sy = 1.25f;
    s_span.view = &s_view;
    build(true);
    expect_rebuild("view", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    s_span.view = NULL;
    build(true);
    expect_rebuild("restore view", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    build(true);
    expect_reuse("reuse after view restore");
    s_target.scale = 1.25f;
    build(true);
    expect_rebuild("target scale", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    s_target.scale = 1.0f;
    build(true);
    expect_rebuild("restore target scale", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    build(true);
    expect_reuse("reuse after target restore");
    printf("invalidations: BGCNT, view, target projection\n");

    /* Atlas generation bump (slot reuse cannot be assumed across it). */
    ++kj_g2d_atlas_generation;
    build(true);
    expect_rebuild("atlas generation", KJ_G2D_AFFINE_REBUILD_ATLAS);
    build(true);
    expect_reuse("reuse after atlas generation");
    /* A simulated eviction via the host atlas generation knob. */
    atlas_generation_bump();
    kj_g2d_bg_cache[0][3].valid = false;
    build(true);
    expect_rebuild("atlas eviction", KJ_G2D_AFFINE_REBUILD_ATLAS);
    printf("invalidations: atlas generation / eviction\n");
}

/* ------------------------- (d) a battle-sized extent still retains
 * HW-C Dec 27: the battle backdrop is a wrapped 512x512 affine layer
 * under a 2x zoom-out matrix, so the span's texture extent is 67x51 tiles
 * (3417 quads) — past the old 2304-quad cap, which made every drawn
 * picture overflow the retained buffer, clear the cache, and rebuild.
 * The extent check allows up to 8192 quads; the retained buffer must
 * cover that whole range, or any layer in 2305..8192 silently degrades
 * to a rebuild per picture. */
static void test_large_extent_retention(void) {
    init_scene();
    const uint16_t cnt = 0xA000u | (3u << 8); /* 512x512 wrap, scr base 3 */
    set_shifted(3, 0, 0, cnt);
    s_regs[0x31] = 2; /* PA = 0x200: 2x zoom out */
    s_regs[0x37] = 2; /* PD = 0x200 */
    fill_map(17, cnt);
    fill_tile(17, 1);
    s_span.dispcnt |= 1u << 30;
    build(true);
    expect_rebuild("battle-sized first build", KJ_G2D_AFFINE_REBUILD_ATLAS);
    assert(kj_g2d_bg_cache[0][3].count == 67u * 51u);
    assert(kj_g2d_affine_shifted == 0); /* the general (matrix) path */
    build(true);
    expect_reuse("battle-sized second picture");
    assert(kj_g2d_bg_cache[0][3].count == 67u * 51u);

    /* The overflow must stay impossible, not merely absent: a scroll step
     * on the zoomed layer changes only the matrix key (a true rebuild),
     * and the picture after that must reuse again. */
    const uint32_t rx = (uint32_t)(8 * 256) & 0x0FFFFFFFu;
    memcpy(s_regs + 0x38, &rx, 4);
    build(true);
    expect_rebuild("zoomed scroll", KJ_G2D_AFFINE_REBUILD_TRANSFORM);
    build(true);
    expect_reuse("reuse after zoomed scroll");
    printf("large extents: zoomed 3417-quad layer retained, not rebuilt per picture\n");
}

/* ------------------------------------------- (e) separate cache entries */

static void test_two_layers(void) {
    init_scene();
    const uint16_t cnt2 = 0x4000u | (1u << 8); /* 256x256 no wrap, scr base 1 */
    const uint16_t cnt3 = 0x6000u | (4u << 8); /* 256x256 wrap, scr base 4 */
    set_shifted(2, 5, 3, cnt2);
    set_shifted(3, -21, 17, cnt3);
    fill_map(19, cnt2);
    fill_map(23, cnt3);
    fill_tile(19, 1);
    fill_tile(23, 1);
    s_span.dispcnt = 2u | (1u << 10) | (1u << 11); /* mode 2, BG2 and BG3 affine */
    const uint32_t layers = (1u << 2) | (1u << 3);
    kj_g2d_prepare_span(&s_span, layers, true, &s_pr);
    assert(s_pr.bg_ok[2] && s_pr.bg_ok[3]);
    assert(kj_g2d_affine_rebuilt == 2);
    kj_g2d_affine_rebuilt = kj_g2d_affine_reused = 0;
    kj_g2d_prepare_span(&s_span, layers, true, &s_pr);
    assert(kj_g2d_affine_reused == 2 && kj_g2d_affine_rebuilt == 0);
    const uint32_t q3 = kj_g2d_bg_cache[0][3].count;
    kj_v2d q3_first[16];
    memcpy(q3_first, kj_g2d_bg_cache[0][3].quads, sizeof(q3_first));

    kj_g2d_affine_reused = kj_g2d_affine_rebuilt = 0;
    memset(kj_g2d_affine_reason, 0, sizeof(kj_g2d_affine_reason));
    /* Touch BG2's map only. BG3 must stay reused. */
    s_vram[1 * 0x800u] = 20;
    kj_g2d_prepare_span(&s_span, layers, true, &s_pr);
    assert(kj_g2d_affine_reused == 1 && kj_g2d_affine_rebuilt == 1);
    assert(kj_g2d_affine_reason[KJ_G2D_AFFINE_REBUILD_MAP] == 1);
    assert(kj_g2d_bg_cache[0][3].count == q3);
    assert(memcmp(q3_first, kj_g2d_bg_cache[0][3].quads, sizeof(q3_first)) == 0);
    printf("two layers: independent caches, BG2 map change did not rebuild BG3\n");
}

int main(void) {
    test_shifted_vertices();
    test_reuse_and_invalidation();
    test_large_extent_retention();
    test_two_layers();
    printf("affine retained tests passed\n");
    return 0;
}
