/*
 * side_quads_test.c: the side columns of a text BG, drawn and compared.
 *
 * g2d_sides.c makes the quads; this file rasterises them the way the PICA
 * samples texel centres and checks every side pixel against the map pixel
 * its rule names. The map here is synthetic: each cell has its own tile and
 * its own flips, and a colour says which map pixel it is.
 */
#include "graphics/g2d/g2d_internal.h"

#include "graphics/resources/atlas.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_QUADS 1024u
#define HIDDEN (-1)

kj_g2d_stats kj_g2d_counters;

static kj_v2d s_quads[MAX_QUADS * 4u];
static uint16_t s_slots[MAX_QUADS];
static int s_map_w, s_map_h;
static int s_canvas[192][320];
static int s_failures;

/* Atlas slot = map cell; the flips vary from cell to cell. */
static bool cell_hflip(int cell) {
    return ((cell * 7 + 3) & 4) != 0;
}

static bool cell_vflip(int cell) {
    return ((cell * 5 + 1) & 8) != 0;
}

bool kj_g2d_text_tile(const kj_g2d_span *c, int bg, int x, int y, kj_g2d_run *out,
                      kj_g2d_text_ref *ref) {
    (void)c;
    (void)bg;
    (void)out;
    const int cell = ((y & (s_map_h - 1)) >> 3) * (s_map_w >> 3) + ((x & (s_map_w - 1)) >> 3);
    *ref = (kj_g2d_text_ref){(uint16_t)cell, cell_hflip(cell), cell_vflip(cell)};
    return true;
}

static int map_pixel(int x, int y) {
    return (y & (s_map_h - 1)) * s_map_w + (x & (s_map_w - 1));
}

/* The map pixel an atlas texel holds. */
static int texel(int u, int v) {
    const int cell = (v >> 3) * KJ_ATLAS_TILES_PER_ROW + (u >> 3);
    const int px = cell_hflip(cell) ? 7 - (u & 7) : (u & 7);
    const int py = cell_vflip(cell) ? 7 - (v & 7) : (v & 7);
    const int columns = s_map_w >> 3;
    return map_pixel((cell % columns) * 8 + px, (cell / columns) * 8 + py);
}

static void draw(const kj_v2d *q) {
    for (int x = q[0].x; x < q[1].x; ++x) {
        const float along = ((float)x + 0.5f - q[0].x) / (float)(q[1].x - q[0].x);
        const float top = q[0].y + along * (q[1].y - q[0].y);
        const float bottom = q[2].y + along * (q[3].y - q[2].y);
        for (int y = 0; y < 192; ++y) {
            const float middle = (float)y + 0.5f;
            if (middle < top || middle >= bottom) {
                continue;
            }
            const float down = (middle - top) / (bottom - top);
            const int u = (int)floorf((q[0].u + along * (q[1].u - q[0].u)) / KJ_ATLAS_UV_UNIT);
            const int v = (int)floorf((q[0].v + down * (q[2].v - q[0].v)) / KJ_ATLAS_UV_UNIT);
            s_canvas[y][x + 32] = texel(u, v);
        }
    }
}

static void render(const kj_side_rule *rule, int size, int hofs, int vofs) {
    uint8_t regs[KJ_LINE_REG_BYTES] = {0};
    kj_g2d_run run = {.v = s_quads, .cap = MAX_QUADS, .ext = true, .slots = s_slots};
    kj_g2d_span span = {.regs = regs, .y0 = 0, .y1 = 192};

    s_map_w = (size & 1) ? 512 : 256;
    s_map_h = (size & 2) ? 512 : 256;
    regs[0x09] = (uint8_t)(size << 6);
    regs[0x10] = (uint8_t)hofs;
    regs[0x11] = (uint8_t)(hofs >> 8);
    regs[0x12] = (uint8_t)vofs;
    regs[0x13] = (uint8_t)(vofs >> 8);
    for (int y = 0; y < 192; ++y) {
        for (int x = 0; x < 320; ++x) {
            s_canvas[y][x] = HIDDEN;
        }
    }
    const uint32_t count = kj_g2d_side_quads(&span, 0, rule, &run);
    if (count != run.count || count == 0 || count > MAX_QUADS) {
        printf("FAIL quad count %u\n", (unsigned)count);
        ++s_failures;
    }
    for (uint32_t i = 0; i < run.count; ++i) {
        draw(s_quads + i * 4u);
    }
}

/* The map pixel the rule names, by the definitions in kj_side_rules.h. */
static int wanted(const kj_side_rule *rule, int hofs, int vofs, int x, int y) {
    int column = x + hofs;

    if (rule->kind == KJ_SIDE_EDGE) {
        column = x < 0 ? hofs : hofs + 255;
    } else if (rule->kind == KJ_SIDE_MIRROR && column < rule->left) {
        column = 2 * rule->left - 1 - column;
    } else if (rule->kind == KJ_SIDE_MIRROR && column >= rule->right) {
        column = 2 * rule->right - 1 - column;
    }
    return map_pixel(column, y + vofs);
}

static void check_exact(const char *name, const kj_side_rule *rule, int size, int hofs, int vofs) {
    int bad = 0;

    render(rule, size, hofs, vofs);
    for (int y = 0; y < 192; ++y) {
        for (int x = -32; x < 288; ++x) {
            const bool side = x < 0 || x >= 256;
            const int want = side ? wanted(rule, hofs, vofs, x, y) : HIDDEN;
            bad += s_canvas[y][x + 32] != want;
        }
    }
    if (bad != 0) {
        printf("FAIL %s at (%d, %d): %d pixels\n", name, hofs, vofs, bad);
        ++s_failures;
    }
}

/* Bent columns have no holes, stay out of the DS columns, and lie within a
 * line of the parabola. */
static void check_bend(const kj_side_rule *rule) {
    int bad = 0;

    render(rule, 0, 0, 0);
    for (int y = 0; y < 192; ++y) {
        for (int x = -32; x < 288; ++x) {
            const int got = s_canvas[y][x + 32];
            if (x >= 0 && x < 256) {
                bad += got != HIDDEN;
                continue;
            }
            const int source = x < 0 ? x + 32 : x - 32;
            const double fall =
                (rule->fall_top + (rule->fall_bottom - rule->fall_top) * y / 191.0) / 16384.0;
            const double drop =
                fall * ((x - 127.5) * (x - 127.5) - (source - 127.5) * (source - 127.5));
            const double line = y - drop < 0 ? 0 : y - drop;
            bad += got == HIDDEN || got % 256 != source || fabs(got / 256 - line) > 1.6;
        }
    }
    if (bad != 0) {
        printf("FAIL bend: %d pixels\n", bad);
        ++s_failures;
    }
}

int main(void) {
    const kj_side_rule map = {.kind = KJ_SIDE_MAP};
    const kj_side_rule edge = {.kind = KJ_SIDE_EDGE};
    const kj_side_rule mirror = {.kind = KJ_SIDE_MIRROR, .left = 0, .right = 384};
    const kj_side_rule bend = {.kind = KJ_SIDE_BEND, .fall_top = 23, .fall_bottom = 30};

    for (int hofs = 0; hofs < 512; hofs += 7) {
        check_exact("map", &map, 0, hofs, hofs / 2);
        check_exact("wide map", &map, 3, hofs, 511 - hofs);
        check_exact("edge", &edge, 1, hofs, hofs / 3);
    }
    for (int hofs = 0; hofs <= 128; ++hofs) {
        check_exact("mirror", &mirror, 3, hofs, 128 + hofs);
    }
    check_bend(&bend);
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    puts("PASS side columns: map, edge, mirror and bend rules");
    return 0;
}
