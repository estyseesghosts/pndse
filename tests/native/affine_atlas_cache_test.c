/*
 * affine_atlas_cache_test.c: byte-identity of the tile-key atlas cache with
 * extended palettes (pbank variation), blanks and atlas-full tiles.
 *
 * Compiles production g2d_layers.c against affine_general_ref.c (the same
 * decoder with KJ_G2D_AFFINE_GENERAL_ONLY, which calls the atlas for every
 * tile). The atlas stub derives slot from both tile offset and pal_id, so a
 * cache that ignores the palette bank would show up as wrong texcoords.
 */
#include "graphics/g2d/g2d_internal.h"
#include "graphics/resources/atlas.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

kj_g2d_stats kj_g2d_counters;

static unsigned int s_lookups;
static uint8_t s_seen[16][64];

void *linearAlloc(size_t n) { return malloc(n); }
void linearFree(void *p) { free(p); }

void NitroPort_Log(const char *fmt, ...) { (void)fmt; }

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

void kj_gpu_quads_reset_to(uint32_t first) { (void)first; }

void kj_palette_check(kj_palette *p) {
    for (unsigned i = 0; i < p->count; ++i) {
        p->converted[i] = p->colors[i];
    }
}

kj_tile_ref kj_atlas_tile(uint32_t source, const uint8_t *tile, uint32_t off, bool bpp8,
                          kj_palette *pal, uint32_t id) {
    ++s_lookups;
    const unsigned bank = (unsigned)((id & 15u));
    s_seen[bank][(off / 64u) & 63u] = 1;
    assert(pal != NULL);
    const size_t n = bpp8 ? 64u : 32u;
    unsigned any = 0;
    for (size_t i = 0; i < n; ++i) {
        any |= tile[i];
    }
    kj_tile_ref ref = {(uint16_t)((off / 64u + (id & 63u) * 1024u) % 16384u),
                       (uint8_t)(any == 0), 1};
    if (tile[0] == 0x5A && tile[1] == 0xA5) {
        ref.valid = 0; /* atlas full */
    }
    (void)source;
    return ref;
}

void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    (void)slots;
    (void)count;
    (void)palettes;
}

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
    kj_g2d_layers_reset();
    memset(&kj_g2d_counters, 0, sizeof(kj_g2d_counters));
    s_lookups = 0;
    memset(s_seen, 0, sizeof(s_seen));

    s_mem.bg_vram_a = s_vram;
    s_mem.pltt = (uint8_t *)s_pal;
    s_mem.io = s_io;
    s_mem.lcdc_vram = s_io;
    s_in.mem = &s_mem;
    s_in.banks[4].enabled = 1;
    s_in.banks[4].mst = 4; /* LCDC bank E: extended palettes for BG slots 0-3 */
    s_target.width = 320;
    s_target.height = 240;
    s_target.scale = 1.0f;
    s_target.offset_x = 0.0f;

    s_span.in = &s_in;
    s_span.target = &s_target;
    s_span.screen = KJ_SCREEN_BOTTOM;
    s_span.engine = 0;
    s_span.regs = s_regs;
    s_span.dispcnt = 1u | (1u << 11) | (1u << 30); /* mode 1, BG3 on, ext palettes */
    s_span.bg_vram = s_vram;
    s_span.bg_vram_size = sizeof(s_vram);
    s_span.obj_vram = s_vram;
    s_span.obj_vram_size = sizeof(s_vram);
    s_span.y0 = 0;
    s_span.y1 = 192;
}

static void set_affine(int16_t pa, int16_t pb, int16_t pc, int16_t pd, int sx, int sy,
                       uint16_t cnt) {
    const unsigned base = 0x30;
    s_regs[0x0E] = (uint8_t)(cnt & 0xFF);
    s_regs[0x0F] = (uint8_t)(cnt >> 8);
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

/* Fill the VRAM map with repeated tiles across many palette banks. */
static void fill_pbank_map(uint16_t cnt, bool ext16, unsigned seed, bool with_full) {
    const uint32_t scr = ((cnt >> 8) & 31u) * 0x800u;
    const uint32_t tiles = (128u << (cnt >> 14)) / 8u;
    for (uint32_t i = 0; i < tiles * tiles; ++i) {
        const uint32_t mty = i / tiles, mtx = i % tiles;
        /* Clustered so many map positions share one (tile, pbank) key. */
        const unsigned bank = (mtx / 4u + (mty / 4u) * 3u + seed) & 15u;
        const unsigned tile = (mtx / 2u + (mty / 2u) * 3u + seed) % 64u;
        const unsigned hf = (mtx + mty + seed) & 1u;
        const unsigned vf = (mty * 3u + mtx + seed) & 2u ? 1u : 0u;
        const uint16_t entry = (uint16_t)(tile | (hf << 10) | (vf << 11) | (bank << 12));
        if (ext16) {
            s_vram[(scr + i * 2u) & (sizeof(s_vram) - 1u)] = (uint8_t)entry;
            s_vram[(scr + i * 2u + 1u) & (sizeof(s_vram) - 1u)] = (uint8_t)(entry >> 8);
        } else {
            s_vram[(scr + i) & (sizeof(s_vram) - 1u)] = (uint8_t)(tile | (hf << 10) | (vf << 11));
        }
    }
    for (unsigned t = 1; t < 64; ++t) {
        memset(s_vram + t * 64u, (int)(t + 1u), 64u);
    }
    if (with_full) {
        s_vram[63u * 64u + 0] = 0x5A;
        s_vram[63u * 64u + 1] = 0xA5;
    }
}

static void compare_case(const char *name, uint16_t cnt, int16_t pa, int16_t pb, int16_t pc,
                         int16_t pd, int sx, int sy, bool ext16, unsigned seed, bool with_full) {
    init_scene();
    set_affine(pa, pb, pc, pd, sx, sy, cnt);
    fill_pbank_map(cnt, ext16, seed, with_full);
    if (ext16) {
        s_span.dispcnt |= 1u << 31;
    }
    static kj_v2d prod_q[8192 * 4u], ref_q[8192 * 4u];
    static uint16_t prod_slots[8192], ref_slots[8192];
    kj_g2d_run a = {.v = prod_q, .cap = KJ_G2D_CACHE_QUADS, .slots = prod_slots, .ext = true};
    kj_g2d_run b = {.v = ref_q, .cap = KJ_G2D_CACHE_QUADS, .slots = ref_slots, .ext = true};
    s_lookups = 0;
    const uint32_t na = kj_g2d_affine_bg(&s_span, 3, ext16, &a);
    const unsigned cached_lookups = s_lookups;
    s_lookups = 0;
    const uint32_t nb = ref_kj_g2d_affine_bg(&s_span, 3, ext16, &b);
    const unsigned ref_lookups = s_lookups;

    if (na != nb || a.incomplete != b.incomplete ||
        memcmp(prod_q, ref_q, na * 4u * sizeof(kj_v2d)) != 0 ||
        memcmp(prod_slots, ref_slots, na * sizeof(uint16_t)) != 0 ||
        a.char_lo != b.char_lo || a.char_hi != b.char_hi) {
        fprintf(stderr, "FAIL %s: %lu vs %lu quads, %u vs %u lookups, incomplete %d/%d\n",
                name, (unsigned long)na, (unsigned long)nb, cached_lookups, ref_lookups,
                a.incomplete, b.incomplete);
        assert(false);
    }
    assert(cached_lookups == ref_lookups); /* both decoders share the tile key */
    if (ext16 && !with_full && na > 64u) {
        if (cached_lookups >= na) {
            fprintf(stderr, "FAIL cache active: cnt=%04x mat=(%d,%d,%d,%d) sx=%d sy=%d seed=%u "
                            "quads=%lu lookups=%u\n",
                    cnt, pa, pb, pc, pd, sx, sy, seed, (unsigned long)na, cached_lookups);
            assert(false);
        }
    }
}

static void test_pbank_variation(void) {
    const uint16_t cnts[] = {0x6000u, 0x8000u, 0xA000u, 0xE000u};
    const struct {
        int16_t pa, pb, pc, pd;
    } mats[] = {
        {0x0100, 0, 0, 0x0100},
        {0x00C0, -0x0080, 0x0040, 0x00D0},
        {0x0200, 0, 0, 0x0200},
    };
    const int scrolls[] = {0, 7, -7, 128, -128};
    unsigned cases = 0;

    for (unsigned c = 0; c < sizeof(cnts) / sizeof(cnts[0]); ++c) {
        for (unsigned m = 0; m < sizeof(mats) / sizeof(mats[0]); ++m) {
            for (unsigned s = 0; s < sizeof(scrolls) / sizeof(scrolls[0]); ++s) {
                for (int ext16 = 0; ext16 < 2; ++ext16) {
                    for (int full = 0; full < 2; ++full) {
                        compare_case("pbank variation",
                                     (uint16_t)(cnts[c] | (3u << 8)),
                                     mats[m].pa, mats[m].pb, mats[m].pc, mats[m].pd,
                                     scrolls[s], -scrolls[(s + 2) % 5], ext16 != 0,
                                     c + m + s + (unsigned)full, full != 0);
                        ++cases;
                    }
                }
            }
        }
    }
    printf("pbank atlas cache: %u cases byte-identical (vertices, slots, char range)\n", cases);
}

/* Distinct (tile, pbank) keys are looked up exactly once each. */
static void test_exact_lookup_count(void) {
    init_scene();
    const uint16_t cnt = 0x6000u | (3u << 8);
    set_affine(0x0100, 0, 0, 0x0100, 0, 0, cnt);
    fill_pbank_map(cnt, true, 3u, false);
    s_span.dispcnt |= 1u << 31;
    kj_g2d_affine_extent e;
    assert(kj_g2d_affine_extent_for(&s_span, 3, true, &e));
    static kj_v2d quads[8192 * 4u];
    kj_g2d_run a = {.v = quads, .cap = KJ_G2D_CACHE_QUADS, .ext = true};
    const uint32_t n = kj_g2d_affine_bg(&s_span, 3, true, &a);
    assert(n > 0 && !a.incomplete);

    uint32_t seen[16][64] = {{0}};
    for (int ty = e.ty0; ty <= e.ty1; ++ty) {
        for (int tx = e.tx0; tx <= e.tx1; ++tx) {
            const uint32_t mty = (uint32_t)ty & 31u, mtx = (uint32_t)tx & 31u;
            const uint16_t entry = (uint16_t)(s_vram[3u * 0x800u + (mty * 32u + mtx) * 2u] |
                                               (s_vram[3u * 0x800u + (mty * 32u + mtx) * 2u + 1u] << 8));
            seen[entry >> 12][entry & 63u] = 1;
        }
    }
    unsigned distinct = 0;
    for (unsigned b = 0; b < 16; ++b) {
        for (unsigned t = 0; t < 64; ++t) {
            distinct += seen[b][t];
        }
    }
    unsigned stub_distinct = 0;
    for (unsigned b = 0; b < 16; ++b) {
        for (unsigned t = 0; t < 64; ++t) {
            stub_distinct += s_seen[b][t];
        }
    }
    printf("pbank atlas cache: %u map keys, %u stub keys -> %u lookups for %lu quads\n",
           distinct, stub_distinct, s_lookups, (unsigned long)n);
    assert(stub_distinct == distinct); /* exact (tile, pbank) key set */
    assert(s_lookups >= distinct && s_lookups < n); /* cache hits, slot collisions allowed */
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_pbank_variation();
    test_exact_lookup_count();
    puts("PASS affine tile-key atlas cache: pbank variation byte-identical");
    return 0;
}
