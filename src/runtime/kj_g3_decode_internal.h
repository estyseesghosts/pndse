/*
 * kj_g3_decode_internal.h: the bulk decoder's vertex fast path and command dispatch.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_DECODE_INTERNAL_H
#define KJ_G3_DECODE_INTERNAL_H

#include "kj_g3_exec_internal.h"

static uint8_t s_param_count[256];

/* Vertex fast path for the bulk decoder: everything the general path
 * (submit_vertex) checks is already settled -- inside BEGIN, the open batch
 * matches the material, the current clip matrix has a palette slot in it,
 * no per-vertex texgen, room for the vertex and a quad's indices. Writes
 * the vertex and assembles the primitive inline. Returns false to make the
 * caller take the general path. Kept small: it runs ~14k times a frame in
 * Goldenrod (ARM11 L1 I-cache: coffeepot icachebench). */
static bool fast_vertex(void) {
    if (!s_in_begin || !s_batch_ok || s_cur_gmtx_version != s_clip_version ||
        s_slot_gid != s_cur_gmtx || (s_tex_param >> 30) == 3) {
        return false;
    }
    frame_buf *fb = &s_buf[s_build];
    const uint32_t n = fb->frame.vert_count;
    uint32_t ic = fb->frame.index_count;
    if (n >= KJ_G3_MAX_VERTS || ic + 6 > KJ_G3_MAX_INDICES || ((s_attr >> 16) & 31u) == 0) {
        return false;
    }
    uint32_t *w = (uint32_t *)&fb->verts[n];
    if (s_capture_scene) {
        w[0] = (uint16_t)s_coord[0] | ((uint32_t)(uint16_t)s_coord[1] << 16);
        w[1] =
            (uint16_t)s_coord[2] | ((uint32_t)s_slot_idx << 16) | (s_color_gpu ? s_normal_high : 0);
        w[2] = s_color_gpu ? s_normal_low : s_color_rgba;
        w[3] = (uint16_t)s_texcoord[0] | ((uint32_t)(uint16_t)s_texcoord[1] << 16);
        if (s_rec.active) {
            /* Same texgen-source capture as submit_vertex: decode reaches
             * this fast path for most recorded vertices. */
            const unsigned mode = (unsigned)(s_tex_param >> 30);
            int32_t *dst = s_rec.texsrc[n - s_rec.v0];

            if (mode == 3) {
                dst[0] = s_coord[0];
                dst[1] = s_coord[1];
                dst[2] = s_coord[2];
                dst[3] = s_texcoord_raw[0];
                dst[4] = s_texcoord_raw[1];
                dst[5] = 3;
            } else if (s_rec.texgen_pending) {
                /* Baked texcoord came from the last TEXCOORD/NORMAL
                 * trigger; reproduce exactly that source, the raw in
                 * effect then, and its mode. */
                memcpy(dst, s_texgen_pending, sizeof(*s_rec.texsrc));
            } else {
                /* No trigger yet in this list: the baked texcoord came
                 * from inherited state we cannot reproduce. */
                memset(dst, 0, sizeof(*s_rec.texsrc));
                s_rec.texgen_bad = true;
            }
            s_rec.ntexsrc = (n - s_rec.v0) + 1u;
        }
    }
    fb->vert_gmtx[n] = (uint16_t)s_cur_gmtx;
    fb->vert_light[n] = s_color_gpu ? s_current_light_id : 0xFFFFu;
    fb->vert_alpha[n] = EXPAND5[(s_attr >> 16) & 31u];
    fb->frame.vert_count = n + 1;

    const uint32_t k = s_prim_count++;
    const uint32_t first = s_batch_first_vert;
    uint16_t *idx = fb->indices + ic;
    uint32_t a, b, c, d;
    switch (s_primitive) {
    case 0:
        s_prim_verts[k % 3] = n;
        if (k % 3 != 2) {
            return true;
        }
        a = s_prim_verts[0];
        b = s_prim_verts[1];
        if (a < first || b < first) {
            break;
        }
        idx[0] = (uint16_t)a;
        idx[1] = (uint16_t)b;
        idx[2] = (uint16_t)n;
        ic += 3;
        goto done;
    case 1:
        s_prim_verts[k & 3] = n;
        if ((k & 3) != 3) {
            return true;
        }
        a = s_prim_verts[0];
        b = s_prim_verts[1];
        c = s_prim_verts[2];
        if (a < first || b < first || c < first) {
            break;
        }
        idx[0] = (uint16_t)a;
        idx[1] = (uint16_t)b;
        idx[2] = (uint16_t)c;
        idx[3] = (uint16_t)a;
        idx[4] = (uint16_t)c;
        idx[5] = (uint16_t)n;
        ic += 6;
        goto done;
    case 2:
        if (k < 2) {
            s_prim_verts[k] = n;
            return true;
        }
        a = s_prim_verts[0];
        b = s_prim_verts[1];
        s_prim_verts[0] = b;
        s_prim_verts[1] = n;
        if (a < first || b < first) {
            if (s_strip_parity == 0) {
                emit_triangle(a, b, n);
            } else {
                emit_triangle(b, a, n);
            }
            s_strip_parity ^= 1;
            return true;
        }
        if (s_strip_parity == 0) {
            idx[0] = (uint16_t)a;
            idx[1] = (uint16_t)b;
        } else {
            idx[0] = (uint16_t)b;
            idx[1] = (uint16_t)a;
        }
        idx[2] = (uint16_t)n;
        s_strip_parity ^= 1;
        ic += 3;
        goto done;
    default:
        if (k < 2) {
            s_prim_verts[k] = n;
            return true;
        }
        if ((k & 1) == 0) {
            s_prim_verts[2] = n;
            return true;
        }
        a = s_prim_verts[0];
        b = s_prim_verts[1];
        d = s_prim_verts[2];
        s_prim_verts[0] = d;
        s_prim_verts[1] = n;
        if (a < first || b < first || d < first) {
            emit_triangle(a, b, n);
            emit_triangle(a, n, d);
            return true;
        }
        idx[0] = (uint16_t)a;
        idx[1] = (uint16_t)b;
        idx[2] = (uint16_t)n;
        idx[3] = (uint16_t)a;
        idx[4] = (uint16_t)n;
        idx[5] = (uint16_t)d;
        ic += 6;
        goto done;
    }
    /* triangles/quads touching vertices from before the batch: general path */
    if (s_primitive == 0) {
        emit_triangle(s_prim_verts[0], s_prim_verts[1], n);
    } else {
        emit_triangle(s_prim_verts[0], s_prim_verts[1], s_prim_verts[2]);
        emit_triangle(s_prim_verts[0], s_prim_verts[2], n);
    }
    return true;
done:
    s_batch->index_count += ic - fb->frame.index_count;
    fb->frame.index_count = ic;
    return true;
}

/* Decode one command of the bulk path, with vertex/texcoord fast paths.
 * Every vertex opcode only sets coordinates and shares one vertex tail, so
 * fast_vertex is emitted once: the decode loop has to stay inside the
 * ARM11's 16 KiB I-cache (coffeepot cpu-optimization.md, icachebench: CPI
 * 1.1 up to 16 KiB, 5.6 from 32 KiB). With the fast path inlined into
 * each opcode and both decode branches this function was 14.6 KiB. */
static inline __attribute__((always_inline)) void hot_command(unsigned op, const uint32_t *p) {
#ifndef HGSS_PROFILE_OFF
    ++s_work.hot_ops;
#endif
    /* Zero-parameter commands may point one past the end of a FIFO list. */
    const uint32_t v = op >= 0x20 && op <= 0x28 ? p[0] : 0;
    switch (op) {
    /* Colour/normal/texcoord/begin/end (hot-path Defect 5): only the shapes
     * the baseline decode loop had are kept. COLOR/BEGIN/END fast cases were
     * added later, never shown to win, and grew the loop by ~570 bytes in
     * the one function every FIFO word passes through -- the measured
     * constraint is the 16 KiB I-cache (hg-09: fetch stalls are the largest
     * single cost and ~90% of them are in capture). */
    case 0x22:
        /* Baseline inline shape kept deliberately: routing every
         * TEXCOORD through an outlined helper grew the decode loop and
         * regressed the release build on hardware (hg-04 audit). While a
         * list is recording, the generic body must run: it also records
         * the texgen source this trigger produced, and the fast path
         * skipping that leaves a stale source (wrong regeneration) or
         * marks the whole entry unbakeable. */
        if ((s_tex_param >> 30) != 0 || s_rec.active) {
            break;
        }
        s_texcoord[0] = s_texcoord_raw[0] = (int16_t)v;
        s_texcoord[1] = s_texcoord_raw[1] = (int16_t)(v >> 16);
        return;
    case 0x23:
        s_coord[0] = (int16_t)v;
        s_coord[1] = (int16_t)(v >> 16);
        s_coord[2] = (int16_t)p[1];
        goto vertex;
    case 0x24: /* VTX_10 */
        s_coord[0] = (int16_t)(sign_bits(v, 10) * 64);
        s_coord[1] = (int16_t)(sign_bits(v >> 10, 10) * 64);
        s_coord[2] = (int16_t)(sign_bits(v >> 20, 10) * 64);
        goto vertex;
    case 0x25:
        s_coord[0] = (int16_t)v;
        s_coord[1] = (int16_t)(v >> 16);
        goto vertex;
    case 0x26:
        s_coord[0] = (int16_t)v;
        s_coord[2] = (int16_t)(v >> 16);
        goto vertex;
    case 0x27:
        s_coord[1] = (int16_t)v;
        s_coord[2] = (int16_t)(v >> 16);
        goto vertex;
    case 0x28: /* VTX_DIFF */
        s_coord[0] = (int16_t)(s_coord[0] + sign_bits(v, 10));
        s_coord[1] = (int16_t)(s_coord[1] + sign_bits(v >> 10, 10));
        s_coord[2] = (int16_t)(s_coord[2] + sign_bits(v >> 20, 10));
        goto vertex;
    case 0x21: /* NORMAL without normal texgen (baseline inline shape, see 0x22) */
        if ((s_tex_param >> 30) == 2) {
            break;
        }
        if (s_attr & 0xF) {
            normal_color(v);
        }
        return;
    default:
        break;
    }
    execute(op, p);
    return;
vertex:
    if (s_rec.active) {
        rec_primitive_vertex();
    }
    if (!fast_vertex()) {
        submit_vertex();
    }
}

/* A command completed across FIFO calls still has exactly the same vertex
 * state as a bulk command. Reuse its fast path instead of forcing every
 * split vertex through submit_vertex and the general dispatcher. */
static void fifo_command(unsigned op, const uint32_t *p) {
    hot_command(op, p);
}

static void build_param_table(void) {
    for (unsigned op = 0; op < 256; ++op) {
        s_param_count[op] = (uint8_t)param_count(op);
    }
    s_param_count[0] = 0;
}

/* Bulk packed-FIFO decode (DMA'd display lists): parameters are passed to
 * execute() in place, without per-word calls or copies. A command whose
 * parameters run past the end of the buffer goes through the word-at-a-time
 * path, which also finishes any command left open by an earlier call. */
static u32 s_fifo_calls;

#endif
