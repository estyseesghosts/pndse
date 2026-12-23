/*
 * kj_g3_tests_internal.h: result registers and the BOX/POS/VEC tests.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_TESTS_INTERNAL_H
#define KJ_G3_TESTS_INTERNAL_H

#include "kj_g3_vertex_internal.h"

/* ------------------------------------------------------- results, tests */

static void put32(unsigned offset, uint32_t value) {
    memcpy(NitroPort_IoReg + offset, &value, 4);
}

static uint32_t get32(unsigned offset) {
    uint32_t v;
    memcpy(&v, NitroPort_IoReg + offset, 4);
    return v;
}

static inline void settle_state(void);

void NitroPort_Gx3dSyncResults(void) {
    settle_state();
    const kj_g3_mtx *c = clip_matrix();

    for (int i = 0; i < 16; ++i) {
        put32(0x640 + 4 * i, (uint32_t)c->m[i / 4][i % 4]);
    }
    for (int i = 0; i < 9; ++i) {
        put32(0x680 + 4 * i, (uint32_t)s_vec.m[i / 3][i % 3]);
    }
}

void NitroPort_Gx3dRefreshStatus(void) {
    uint32_t stat = get32(0x600);

    stat &= ~((0x1Fu << 8) | (1u << 13) | (1u << 14) | 1u);
    stat |= (uint32_t)(s_posvec_sp & 31) << 8;
    stat |= (uint32_t)(s_proj_sp & 1) << 13;
    if (s_stack_error) {
        stat |= 1u << 15;
    }
    put32(0x600, stat);
    {
        const frame_buf *fb = &s_buf[s_build];
        const uint32_t polys = fb->frame.index_count / 3;
        const uint32_t verts = fb->frame.vert_count - kj_g3_vertex_reuse_gaps();
        put32(0x604, (polys > 2048 ? 2048 : polys) | ((verts > 6144 ? 6144 : verts) << 16));
    }
}

void NitroPort_Gx3dClearStackError(void) {
    s_stack_error = false;
    s_proj_sp = 0;
    NitroPort_Gx3dRefreshStatus();
}

int NitroPort_Gx3dEarlierSceneUnread(void) {
    return 0;
}

/* Game-facing box tests (Task 7 B). The factors are derived from the
 * authoritative field view, never from a second set of constants. They are
 * conservative: never tighter than the original DS viewport, and 2x keeps
 * the existing extent until non-rendering call sites have been audited. */
static uint32_t s_box_view_gen;
static int s_box_x16 = 20; /* 1.25 * 16 */
static int s_box_y16 = 16; /* 1.00 * 16 */

static void box_view_refresh(void) {
    const kj_field_view_desc *v = kj_field_view_current();
    if (v->view_generation == s_box_view_gen) {
        return;
    }
    const float fx = v->clip_hx * 16.0f, fy = v->clip_hy * 16.0f;
    int nx = (int)fx + ((float)(int)fx < fx ? 1 : 0);
    int ny = (int)fy + ((float)(int)fy < fy ? 1 : 0);
    if (nx < 20) {
        nx = 20; /* do not tighten game-facing tests below legacy */
    }
    if (ny < 16) {
        ny = 16; /* DS viewport is never tightened vertically */
    }
    s_box_x16 = nx;
    s_box_y16 = ny;
    s_box_view_gen = v->view_generation;
}

/* Which of the six view planes all eight corners of the box are outside of;
 * 0 when the box may be in view. */
static unsigned box_outside(const kj_g3_mtx *c, const uint32_t *p) {
    const int32_t x = sign_bits(p[0], 16), y = sign_bits(p[0] >> 16, 16);
    const int32_t z = sign_bits(p[1], 16), w = sign_bits(p[1] >> 16, 16);
    const int32_t h = sign_bits(p[2], 16), d = sign_bits(p[2] >> 16, 16);
    unsigned all_out = 0x3F;
    /* The corners are sums of the box origin's row and the three edge
     * rows: 16 products instead of 128, same exact 64-bit sums (O3DS: 5,300
     * ticks per test, o3ds-log-0). */
    int64_t base[4], ex[4], ey[4], ez[4];
    for (int j = 0; j < 4; ++j) {
        base[j] = (int64_t)x * c->m[0][j] + (int64_t)y * c->m[1][j] + (int64_t)z * c->m[2][j] +
                  (int64_t)4096 * c->m[3][j];
        ex[j] = (int64_t)w * c->m[0][j];
        ey[j] = (int64_t)h * c->m[1][j];
        ez[j] = (int64_t)d * c->m[2][j];
    }
    /* Widen both axes from the effective field view. The 16-denominator
     * fixed point keeps this exact and division-free; legacy is 5/4 x and
     * 4/4 y, i.e. byte-identical to the original behaviour. */
    box_view_refresh();
    for (int i = 0; i < 8 && all_out != 0; ++i) {
        int64_t o[4];
        for (int j = 0; j < 4; ++j) {
            int64_t v = base[j];
            if (i & 1) {
                v += ex[j];
            }
            if (i & 2) {
                v += ey[j];
            }
            if (i & 4) {
                v += ez[j];
            }
            o[j] = v >> 12;
        }
        const int64_t w5 = o[3] * s_box_x16;
        const int64_t h4 = o[3] * s_box_y16;
        const int64_t wx = s_wide ? (w5 + (w5 < 0 ? 15 : 0)) >> 4 : o[3];
        const int64_t wy = s_wide ? (h4 + (h4 < 0 ? 15 : 0)) >> 4 : o[3];
        unsigned out = 0;
        out |= (o[0] < -wx) ? 0x01u : 0u;
        out |= (o[0] > wx) ? 0x02u : 0u;
        out |= (o[1] < -wy) ? 0x04u : 0u;
        out |= (o[1] > wy) ? 0x08u : 0u;
        out |= (o[2] < -o[3]) ? 0x10u : 0u;
        out |= (o[2] > o[3]) ? 0x20u : 0u;
        all_out &= out;
    }
    return all_out;
}

static void report_box_test(unsigned all_out) {
    uint32_t stat = get32(0x600) & ~0x3u;
#ifndef HGSS_PROFILE_OFF
    ++s_stats.box_tests;
#endif
    frame_buf *fb = build();
    ++fb->frame.box_tests;
    /* Four-way pop-in diagnosis (pixel-perfect-2 Task 4A). Development-only:
     * treat every queried box as visible so a producer-side rejection cannot
     * hide geometry. Never enabled by config.txt. */
    if (!kj_field_view_box_cull_enabled()) {
        all_out = 0x3Fu;
    }
    if (all_out == 0) {
        stat |= 0x2u;
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_stats.box_culled;
#endif
        ++fb->frame.box_culled;
        if (all_out == 0x20u) {
            ++fb->frame.box_culled_far;
        }
    }
    put32(0x600, stat);
}

static void box_test(const uint32_t *p) {
    report_box_test(box_outside(clip_matrix(), p));
}

static void pos_test(const uint32_t *p) {
    s_coord[0] = (int16_t)sign_bits(p[0], 16);
    s_coord[1] = (int16_t)sign_bits(p[0] >> 16, 16);
    s_coord[2] = (int16_t)sign_bits(p[1], 16);
    const kj_g3_mtx *c = clip_matrix();
    for (int j = 0; j < 4; ++j) {
        const int64_t o = ((int64_t)s_coord[0] * c->m[0][j] + (int64_t)s_coord[1] * c->m[1][j] +
                           (int64_t)s_coord[2] * c->m[2][j] + (int64_t)4096 * c->m[3][j]) >>
                          12;
        put32(0x620 + 4 * j, (uint32_t)o);
    }
}

static void vec_test(uint32_t p) {
    int32_t in[3], out[3];
    for (int j = 0; j < 3; ++j) {
        in[j] = sign_bits(p >> (j * 10), 10) * 8;
    }
    transform_vector(in, &s_vec, out);
    for (int j = 0; j < 3; ++j) {
        /* 4.12 with the sign extended into bits 12-15 */
        uint16_t v = (uint16_t)out[j];
        memcpy(NitroPort_IoReg + 0x630 + 2 * j, &v, 2);
    }
}

/* Rare game-visible geometry tests. Keeping their fixed-point bodies out of
 * the hot opcode switch reduces the common execute() footprint (Old 3DS has
 * a 16 KiB L1 I-cache and no L2: coffeepot cpu-optimization.md). These are
 * unconditional DS register writes and must still run at the same point in
 * the command stream; this is code motion, not a skip. */
static void __attribute__((noinline, cold)) execute_geometry_tests(unsigned op, const uint32_t *p) {
    switch (op) {
    case 0x70:
        box_test(p);
        break;
    case 0x71:
        pos_test(p);
        break;
    case 0x72:
        vec_test(p[0]);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------- swap */

#endif
