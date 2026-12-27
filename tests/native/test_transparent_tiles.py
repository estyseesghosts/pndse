#!/usr/bin/env python3
"""Host tests for retained BG/OBJ layers over blank tiles and a full atlas,
for the edge-stretched side bands and for side columns made by a rule.

g2d_layers.c and g2d_retained.c are compiled whole; the retained-layer
builders are extracted from g2d.c. Small headers stand in for libctru and
citro3d, and an atlas stub distinguishes blank tiles and models an atlas-full
result. The PICA is not exercised.
"""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
G2D = (ROOT / "src/graphics/g2d/g2d.c").read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end] + "\n"


CTRU = r"""
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
typedef struct { int unused; } C3D_Tex;
typedef struct { int unused; } C3D_RenderTarget;
void *linearAlloc(size_t size);
void linearFree(void *p);
"""

PARTS = [
    "typedef kj_g2d_drawable drawable;\n",
    G2D[G2D.index("#define ART_KEY_START"):G2D.index("#define ART_REST")],
    G2D[G2D.index("static const int s_text_sizes"):G2D.index("static uint64_t s_logged_key")],
    function(G2D, "static uint64_t art_key_add("),
    function(G2D, "static void text_art_tiles("),
    function(G2D, "static void text_key("),
    function(G2D, "static void text_map_range("),
    function(G2D, "static const uint8_t *text_ext_src("),
    function(G2D, "static bool art_tiles_same("),
    function(G2D, "static const kj_side_rule *side_rule("),
    function(G2D, "static void layer_drawables("),
    function(G2D, "static bool text_bg_retained("),
    function(G2D, "static bool objs_retained("),
    function(G2D, "static drawable quads_by_row("),
    function(G2D, "static bool quad_reaches("),
    function(G2D, "static drawable quads_trimmed("),
]

HARNESS = r"""
#include "graphics/g2d/g2d_internal.h"
#include "graphics/g2d/wideart.h"
#include "graphics/resources/atlas.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KJ_DEBUG_NO_WIDEART 1u
#define KJ_DEBUG_ART_KEYS 2u

static int s_atlas_full;

kj_g2d_stats kj_g2d_counters;

void *linearAlloc(size_t size) { return malloc(size); }
void linearFree(void *p) { free(p); }
void kj_palette_check(kj_palette *p) { (void)p; }
kj_tile_ref kj_atlas_tile(uint32_t source, const uint8_t *tile, uint32_t offset, bool bpp8,
                          kj_palette *pal, uint32_t pal_id) {
    (void)source;
    (void)pal;
    (void)pal_id;
    bool blank = true;
    for (unsigned i = 0; i < (bpp8 ? 64u : 32u); ++i) {
        blank = blank && tile[i] == 0;
    }
    const kj_tile_ref ref = {(uint16_t)(offset / 32 + 1), blank, !s_atlas_full || blank};
    return ref;
}
void kj_atlas_touch(const uint16_t *slots, uint32_t count) {
    (void)slots;
    (void)count;
}
static kj_side_rule s_rule;
static uint32_t s_rules;
const kj_side_rule *kj_side_rules(uint32_t *count) {
    *count = s_rules;
    return &s_rule;
}
static unsigned s_recolored, s_recolored_quads;
void kj_atlas_recolor(const uint16_t *slots, uint32_t count, kj_palette *palettes) {
    (void)slots, (void)palettes;
    s_recolored_quads = count;
    ++s_recolored;
}
kj_v2d *kj_gpu_quads_alloc(uint32_t quads, uint32_t *first) {
    (void)quads;
    (void)first;
    return NULL;
}
void kj_gpu_quads_reset_to(uint32_t used) { (void)used; }
bool kj_text_owns_tile(int engine, int bg, int hofs, int vofs, int x, int y) {
    (void)engine, (void)bg, (void)hofs, (void)vofs, (void)x, (void)y;
    return false;
}
int kj_layout_obj_dx(const kj_layout_row *rows, uint32_t n, int cx, int cy) {
    (void)rows, (void)n, (void)cx, (void)cy;
    return 0;
}
uint32_t kj_wideart_count(void) { return 0; }
static uint32_t kj_script_debug(void) { return 0; }
static uint32_t layer_bands(const kj_g2d_span *c, int bg, kj_g2d_layer_cache *lc,
                            bool tiles_known) {
    (void)c, (void)bg, (void)lc, (void)tiles_known;
    return 0;
}

$PARTS

static uint8_t palettes[0x800], oam[0x800], regs[0x70];
static uint8_t bg[0x80000], obj[0x40000], lcdc[0xA4000];

static void write16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void exercise(int engine) {
    memset(palettes, 0, sizeof(palettes));
    memset(oam, 0, sizeof(oam));
    memset(regs, 0, sizeof(regs));
    memset(bg, 0, sizeof(bg));
    memset(obj, 0, sizeof(obj));
    for (int e = 0; e < 2; ++e) {
        for (int i = 0; i < 128; ++i) {
            write16(oam + e * 0x400 + i * 8, 0x200);
        }
    }
    kj_ds_memory mem = {.pltt = palettes, .oam = oam, .lcdc_vram = lcdc};
    kj_frame_input input = {.mem = &mem};
    kj_g2d_span c = {.in = &input,
                     .screen = KJ_SCREEN_TOP,
                     .engine = engine,
                     .regs = regs,
                     .bg_vram = bg,
                     .bg_vram_size = engine ? 0x20000 : 0x80000,
                     .obj_vram = obj,
                     .obj_vram_size = engine ? 0x20000 : 0x40000,
                     .y0 = 0,
                     .y1 = 192};
    kj_g2d_layer_cache *lc = &kj_g2d_bg_cache[engine][0];
    drawable draw, band, edge, sub[9];
    unsigned before;

    /* Every map position names one blank tile. */
    write16(regs + 8, 0x0100);
    for (int i = 0; i < 1024; ++i) {
        write16(bg + 0x800 + i * 2, 7);
    }
    before = kj_g2d_rebuilt_layers;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 0);
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 0);
    assert(kj_g2d_rebuilt_layers == before + 1);
    /* A later write into the blank tile is noticed. */
    bg[7 * 32] = 1;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 32 * 24);
    assert(kj_g2d_rebuilt_layers == before + 2 && edge.count == 0);
    assert(lc->edge == NULL); /* off: not even allocated */

    /* A full atlas is not retained. */
    palettes[engine * 0x400 + 2] = 1;
    bg[7 * 32] = 2;
    s_atlas_full = 1;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 0);
    assert(!lc->valid);
    s_atlas_full = 0;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 32 * 24);
    assert(lc->valid);

    /* Only a colour changed: the quads stand and their slots are recoloured. */
    before = s_recolored;
    palettes[engine * 0x400 + 2] = 2;
    const kj_v2d first = draw.base[0];
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && draw.count == 32 * 24);
    assert(s_recolored == before + 1 && memcmp(&first, draw.base, sizeof(first)) == 0);
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && s_recolored == before + 1);
    /* A colour and a tile together rebuild. */
    palettes[engine * 0x400 + 2] = 3;
    bg[7 * 32] = 1;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && s_recolored == before + 1);
    assert(draw.count == 32 * 24);

    /* Turning edge stretch on rebuilds: 24 rows, two sides. */
    c.edge_stretch = true;
    before = kj_g2d_rebuilt_layers;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 48);
    assert(kj_g2d_rebuilt_layers == before + 1);
    const kj_v2d *q = edge.base;
    int16_t u0, v0, u1, v1;
    kj_atlas_slot_uv(8, &u0, &v0, &u1, &v1);
    assert(q[0].x == -32 && q[1].x == 0 && q[4].x == 256 && q[5].x == 288);
    assert(q[0].y == 0 && q[2].y == 8 && q[0].u == q[1].u);
    assert(q[0].u == u0 + 8 && q[4].u == u0 + 7 * 16 + 8);
    assert(q[0].v == v0 + 8 && q[2].v == v0 + 8 + 7 * 16);
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 48);
    assert(kj_g2d_rebuilt_layers == before + 1);
    /* A horizontal flip swaps which tile column is the screen's edge. */
    for (int i = 0; i < 1024; ++i) {
        write16(bg + 0x800 + i * 2, 7 | 0x400);
    }
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 48);
    q = edge.base;
    assert(q[0].u == u0 + 7 * 16 + 8 && q[4].u == u0 + 8);
    c.edge_stretch = false;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 0);

    /* A rule for this layer: its sides follow the DS columns' quads in the
     * retained buffer (24 rows of 4 tiles on 2 sides) and fade with them. A
     * screen with a wide layout has no use for the rule. */
    text_art_tiles(&c, 0, &lc->art);
    s_rule = (kj_side_rule){.art = lc->art.hash, .kind = KJ_SIDE_MAP};
    s_rules = 1;
    lc->valid = false;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge));
    assert(draw.count == 32 * 24 && edge.count == 24 * 4 * 2);
    assert(edge.base == draw.base + draw.count * 4u && lc->count == draw.count + edge.count);
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 24 * 4 * 2);
    write16(palettes + (engine ? 0x400 : 0) + 2, 0x1234);
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 24 * 4 * 2);
    assert(s_recolored_quads == draw.count + edge.count);
    s_rule.art ^= 1;
    lc->valid = false;
    assert(text_bg_retained(&c, 0, &draw, &band, &edge) && edge.count == 0);
    s_rules = 0;

    /* An all-blank priority group still watches its character range. */
    uint8_t *sprite = oam + engine * 0x400;
    write16(sprite, 0);
    write16(sprite + 2, 0);
    write16(sprite + 4, 7);
    before = kj_g2d_rebuilt_layers;
    assert(objs_retained(&c, sub) && sub[0].count == 0);
    assert(objs_retained(&c, sub) && sub[0].count == 0);
    assert(kj_g2d_rebuilt_layers == before + 1);
    obj[7 * 32] = 1;
    assert(objs_retained(&c, sub) && sub[0].count == 1);
    assert(kj_g2d_rebuilt_layers == before + 2);

    /* A full atlas is not retained. */
    palettes[engine * 0x400 + 0x202] = 1;
    s_atlas_full = 1;
    assert(objs_retained(&c, sub) && sub[0].count == 0);
    assert(!kj_g2d_obj_cache[engine].valid);
    s_atlas_full = 0;
    assert(objs_retained(&c, sub) && sub[0].count == 1);
    assert(kj_g2d_obj_cache[engine].valid);

    /* A second, ordinary OBJ shares the trainer's priority. Mode and
     * lighting changes must also invalidate the retained vertices. */
    int8_t tags[256] = {0};
    tags[engine * 128] = KJ_OBJ_FIELD_PLAYER;
    mem.oam_wide_dx = tags;
    mem.player_rgb = 0x123456;
    kj_target target = {0};
    c.target = &target;
    c.field_player = true;
    write16(sprite, 88);
    write16(sprite + 2, 120);
    memcpy(sprite + 8, sprite, 6);
    const int widths[] = {40, 32, 64};
    for (int m = 0; m < 3; ++m) {
        target.world.mode = m;
        assert(objs_retained(&c, sub) && sub[0].count == 2);
        const kj_v2d *v = sub[0].base;
        assert(v[0].x == 600 && v[0].y == 440 && v[0].r == 255);
        assert(v[4].x == 640 - widths[m] && v[4].y == 480 - widths[m]);
        assert(v[7].x == 640 && v[7].y == 480);
        assert(v[4].r == 0x56 && v[4].g == 0x34 && v[4].b == 0x12 && v[4].a == 255);
    }
    mem.player_rgb = 0xabcdef;
    assert(objs_retained(&c, sub) && sub[0].base[4].r == 0xef);
    write16(sprite, 88 | (2 << 10));
    assert(objs_retained(&c, sub) && sub[8].count == 1);
    assert(sub[8].base[0].x == 120 && sub[8].base[0].r == 255);

}

/* Every span of a scrolled layer gets the quads that reach it and no others. */
static void span_rows(void) {
    enum { COLS = 3 };
    static kj_v2d v[64 * COLS * 4];

    for (int scroll = 0; scroll < 8; ++scroll) {
        drawable d = {v, 0, 0};
        for (int y = -scroll; y < 192; y += 8) {
            for (int x = 0; x < COLS; ++x) {
                if ((y / 8 + x) % 5 == 0) {
                    continue; /* blank tiles leave gaps, even whole rows */
                }
                kj_v2d *q = v + d.count++ * 4;
                q[0].y = q[1].y = (int16_t)y;
                q[2].y = q[3].y = (int16_t)(y + 8);
            }
        }
        for (int y0 = 0; y0 < 192; ++y0) {
            for (int y1 = y0 + 1; y1 <= 192; ++y1) {
                uint32_t first = d.count, count = 0;
                for (uint32_t i = 0; i < d.count; ++i) {
                    if (v[i * 4].y < y1 && v[i * 4 + 2].y > y0) {
                        first = first == d.count ? i : first;
                        ++count;
                    }
                }
                const drawable rows = quads_by_row(&d, y0, y1), ends = quads_trimmed(&d, y0, y1);
                assert(rows.count == count && (count == 0 || rows.base == v + first * 4));
                assert(ends.count == count && ends.base == rows.base);
            }
        }
    }
    const drawable none = {NULL, 0, 0};
    assert(quads_by_row(&none, 0, 192).count == 0 && quads_trimmed(&none, 0, 192).count == 0);
}

int main(void) {
    span_rows();
    exercise(0);
    exercise(1);
    for (int e = 0; e < 2; ++e) {
        for (int i = 0; i < 4; ++i) {
            kj_g2d_layer_cache_reset(&kj_g2d_bg_cache[e][i]);
        }
        kj_g2d_layer_cache_reset(&kj_g2d_obj_cache[e]);
    }
    puts("PASS G2D transparent tiles, full atlas, edge bands and side rules");
    return 0;
}
"""


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="kj-tiles-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(CTRU, encoding="utf-8")
        (tmp / "citro3d.h").write_text('#include "3ds.h"\n', encoding="utf-8")
        source = tmp / "transparent_tiles.c"
        source.write_text(HARNESS.replace("$PARTS", "\n".join(PARTS)), encoding="utf-8")
        exe = tmp / "transparent_tiles.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-DHGSS_PROFILE_OFF",
                        "-I", tmp.as_posix(), "-I", (ROOT / "src").as_posix(), source.as_posix(),
                        (ROOT / "src/graphics/g2d/g2d_layers.c").as_posix(),
                        (ROOT / "src/graphics/g2d/g2d_retained.c").as_posix(),
                        (ROOT / "src/graphics/g2d/g2d_sides.c").as_posix(),
                        "-lm", "-o", exe.as_posix()], check=True)
        subprocess.run([exe.as_posix()], check=True)


if __name__ == "__main__":
    main()
