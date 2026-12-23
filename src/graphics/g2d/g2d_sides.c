/*
 * g2d_sides.c: a text BG's side columns, made from its own tiles.
 *
 * The rules (runtime/kj_side_rules.h) say which map column each side
 * column shows. Runs of columns inside one tile become one quad, so a side
 * costs about as many quads as the same width of the layer itself.
 */

#include "graphics/g2d/g2d_internal.h"

#include "runtime/kj_side_rules.h"
#include "graphics/resources/atlas.h"

#define DS_WIDTH 256
#define DS_HEIGHT 192
#define SIDE_WIDTH (KJ_LAYOUT_RIGHT - DS_WIDTH)

/* Side columns [x, x + width) of one 8-line row, inside one tile. */
typedef struct side_run {
    int x, width;
    int column; /* the map column x shows */
    int step;   /* map columns per side column: 1, -1, or 0 (repeated) */
} side_run;

/* The map column that side column x shows. May lie outside the map, which
 * the caller wraps. */
static int source_column(const kj_side_rule *rule, int hofs, int x) {
    int column = x + hofs;

    switch (rule->kind) {
    case KJ_SIDE_EDGE:
        return hofs + (x < 0 ? 0 : DS_WIDTH - 1);
    case KJ_SIDE_BEND:
        return x < 0 ? column + SIDE_WIDTH : column - SIDE_WIDTH;
    case KJ_SIDE_MIRROR:
        if (column < rule->left) {
            column = 2 * rule->left - 1 - column;
        } else if (column >= rule->right) {
            column = 2 * rule->right - 1 - column;
        }
        return column;
    case KJ_SIDE_MAP:
    default:
        return column;
    }
}

/* The longest run from column x that stays before `end` and in one tile. */
static side_run next_run(const kj_side_rule *rule, int hofs, int x, int end) {
    side_run run = {.x = x, .width = 1, .column = source_column(rule, hofs, x), .step = 0};

    if (x + 1 == end) {
        return run;
    }
    const int step = source_column(rule, hofs, x + 1) - run.column;
    if (step < -1 || step > 1) {
        return run;
    }
    const int tile = run.column >> 3; /* arithmetic: columns may be negative */
    while (run.x + run.width < end) {
        const int column = source_column(rule, hofs, run.x + run.width);
        if (column != run.column + step * run.width || column >> 3 != tile) {
            break;
        }
        ++run.width;
    }
    run.step = run.width > 1 ? step : 0;
    return run;
}

/* How many lines further down than its source column the BEND rule draws
 * line `y` of column x: the arc's fall is a parabola around the middle of
 * the screen, so the difference of two columns 32 apart is linear in x and
 * a sheared quad follows it exactly. */
static int bend_drop(const kj_side_rule *rule, int x, int y) {
    const float source = x < 0 ? (float)(x + SIDE_WIDTH) : (float)(x - SIDE_WIDTH);
    const float from_middle = (float)x - 127.5f;
    const float source_from_middle = source - 127.5f;
    const float line = y < 0 ? 0.0f : (y > DS_HEIGHT - 1 ? (float)(DS_HEIGHT - 1) : (float)y);
    const float fall = (float)rule->fall_top +
                       (float)(rule->fall_bottom - rule->fall_top) * line / (float)(DS_HEIGHT - 1);
    const float drop = fall *
                       (from_middle * from_middle - source_from_middle * source_from_middle) /
                       (128.0f * 128.0f);

    return (int)(drop + 0.5f);
}

/* One quad of the tile's columns [u0, u1) and lines [v0, v1), in 1/16
 * texels from the tile's corner. */
typedef struct side_texels {
    int u0, u1, v0, v1;
} side_texels;

static void put_side_quad(kj_g2d_run *out, const side_run *run, const int y[4], uint16_t slot,
                          const side_texels *t) {
    int16_t u, v, u_end, v_end;

    if (out->count >= out->cap) {
#ifndef HGSS_PROFILE_OFF
        ++kj_g2d_counters.dropped_quads;
#endif
        return;
    }
    kj_atlas_slot_uv(slot, &u, &v, &u_end, &v_end);
    /* kj_atlas_slot_uv() is inset by one unit; the inset is put back here. */
    const int base_u = u - 1, base_v = v - 1;
    kj_v2d *q = out->v + out->count * 4u;
    const int16_t x0 = (int16_t)run->x, x1 = (int16_t)(run->x + run->width);
    const int16_t tu0 = (int16_t)(base_u + t->u0), tu1 = (int16_t)(base_u + t->u1);
    const int16_t tv0 = (int16_t)(base_v + t->v0), tv1 = (int16_t)(base_v + t->v1);
    q[0] = (kj_v2d){x0, (int16_t)y[0], tu0, tv0, 255, 255, 255, 255};
    q[1] = (kj_v2d){x1, (int16_t)y[1], tu1, tv0, 255, 255, 255, 255};
    q[2] = (kj_v2d){x0, (int16_t)y[2], tu0, tv1, 255, 255, 255, 255};
    q[3] = (kj_v2d){x1, (int16_t)y[3], tu1, tv1, 255, 255, 255, 255};
    out->slots[out->count] = slot;
    ++out->count;
}

/* The run's columns within the tile, its horizontal flip applied. */
static void run_texels(const side_run *run, bool hflip, side_texels *t) {
    const int first = run->column & 7;

    if (run->step == 0) {
        const int column = hflip ? 7 - first : first;
        t->u0 = t->u1 = column * KJ_ATLAS_UV_UNIT + KJ_ATLAS_UV_UNIT / 2;
        return;
    }
    /* Texel edges, in the order the run meets them. */
    const int from = run->step > 0 ? first : first + 1;
    const int to = from + run->step * run->width;
    t->u0 = (hflip ? 8 - from : from) * KJ_ATLAS_UV_UNIT;
    t->u1 = (hflip ? 8 - to : to) * KJ_ATLAS_UV_UNIT;
    t->u0 += t->u0 < t->u1 ? 1 : -1;
    t->u1 += t->u0 < t->u1 ? -1 : 1;
}

/* One run of one 8-line row whose first line is screen line sy. */
static void emit_run(const kj_g2d_span *c, int bg, const kj_side_rule *rule, int sy, int vofs,
                     const side_run *run, kj_g2d_run *out) {
    kj_g2d_text_ref ref;

    if (!kj_g2d_text_tile(c, bg, run->column, sy + vofs, out, &ref)) {
        return;
    }
    side_texels t;
    run_texels(run, ref.hflip, &t);
    const int top = ref.vflip ? 8 * KJ_ATLAS_UV_UNIT - 1 : 1;
    const int bottom = ref.vflip ? 1 : 8 * KJ_ATLAS_UV_UNIT - 1;
    t.v0 = top;
    t.v1 = bottom;
    int y[4] = {sy, sy, sy + 8, sy + 8};
    if (rule->kind != KJ_SIDE_BEND) {
        put_side_quad(out, run, y, ref.slot, &t);
        return;
    }
    const int x1 = run->x + run->width;
    /* The far corner is on this run's side of the screen even at x = 0. */
    const int near_x1 = run->x < 0 && x1 == 0 ? -1 : x1;
    y[0] += bend_drop(rule, run->x, sy);
    y[1] += bend_drop(rule, near_x1, sy);
    y[2] += bend_drop(rule, run->x, sy + 8);
    y[3] += bend_drop(rule, near_x1, sy + 8);
    put_side_quad(out, run, y, ref.slot, &t);
    if (sy <= c->y0 && sy + 8 > c->y0) {
        /* Nothing lies above the layer's first line: it fills the gap. */
        const int line = c->y0 - sy;
        const int row = (ref.vflip ? 7 - line : line) * KJ_ATLAS_UV_UNIT + KJ_ATLAS_UV_UNIT / 2;
        const int fill[4] = {c->y0, c->y0, y[0] + line, y[1] + line};
        t.v0 = t.v1 = row;
        put_side_quad(out, run, fill, ref.slot, &t);
    }
}

uint32_t kj_g2d_side_quads(const kj_g2d_span *c, int bg, const kj_side_rule *rule,
                           kj_g2d_run *out) {
    const uint32_t before = out->count;
    const int hofs = r16(c->regs, 0x10 + 4 * bg) & 0x1FF;
    const int vofs = r16(c->regs, 0x12 + 4 * bg) & 0x1FF;
    const int sides[2][2] = {{KJ_LAYOUT_LEFT, 0}, {DS_WIDTH, KJ_LAYOUT_RIGHT}};

    for (int side = 0; side < 2; ++side) {
        for (int x = sides[side][0]; x < sides[side][1];) {
            const side_run run = next_run(rule, hofs, x, sides[side][1]);
            for (int sy = c->y0 - ((c->y0 + vofs) & 7); sy < c->y1; sy += 8) {
                emit_run(c, bg, rule, sy, vofs, &run, out);
            }
            x += run.width;
        }
    }
    return out->count - before;
}
