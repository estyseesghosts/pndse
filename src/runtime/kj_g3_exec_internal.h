/*
 * kj_g3_exec_internal.h: SWAP_BUFFERS, the command dispatcher, direct register writes
 * and the packed FIFO word decoder.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_EXEC_INTERNAL_H
#define KJ_G3_EXEC_INTERNAL_H

#include "kj_g3_tests_internal.h"

static void swap_buffers(uint32_t param) {
    frame_buf *fb = build();
    kj_g3_frame *f = &fb->frame;

    if (s_in_begin) {
        s_in_begin = false;
    }
    close_batch();
    f->verts = fb->verts;
    f->indices = fb->indices;
    f->matrices = fb->matrices;
    f->matrix_gids = fb->matrix_gids;
    f->batches = fb->batches;
    f->lighting = fb->lighting;
    f->vertex_lights = fb->vert_light;
    f->vertex_alpha = fb->vert_alpha;
    f->swap_params = param;
    f->viewport = s_viewport;
    {
        uint16_t d3;
        memcpy(&d3, NitroPort_IoReg + 0x60, 2);
        f->disp3dcnt = d3;
    }
    f->alpha_test_ref = NitroPort_IoReg[0x340] & 31u;
    f->clear_color = get32(0x350);
    f->clear_depth = get32(0x354) & 0x7FFFu;
    f->fog_color = get32(0x358);
    memcpy(&f->fog_offset, NitroPort_IoReg + 0x35C, 2);
    memcpy(f->fog_table, NitroPort_IoReg + 0x360, 32);
    memcpy(f->edge_color, NitroPort_IoReg + 0x330, 16);
    memcpy(f->toon_table, NitroPort_IoReg + 0x380, 64);
    f->serial = ++s_stats.swaps;

    if (s_capture_scene) {
        s_have_display = true;
        s_build ^= 1;
        kj_g3_vertex_reuse_swap(f->vert_count);
#ifndef HGSS_PROFILE_OFF
        ++s_captured_scenes;
#endif
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_discarded_scenes;
        s_discarded_vertices += f->vert_count;
        s_discarded_indices += f->index_count;
#endif
    }
    s_capture_scene = s_capture_requested;

    fb = build();
    memset(&fb->frame, 0, sizeof(fb->frame));
    fb->pool_count = 0;
#ifndef HGSS_PROFILE_OFF
    kj_g3_pool_shadow_rotate();
#endif
    s_current_light_gen = 0;
    s_batch = NULL;
    s_cur_gmtx_version = 0;
#ifndef HGSS_PROFILE_OFF
    ++s_work.epoch_bump_swap;
    ++s_work.epoch_bump_total;
#endif
    matrix_ids_changed();
    s_prim_count = 0;
}

/* ------------------------------------------------------------- dispatch */

static int param_count(unsigned op) {
    switch (op) {
    case 0x10:
    case 0x12:
    case 0x13:
    case 0x14:
    case 0x20:
    case 0x21:
    case 0x22:
    case 0x24:
    case 0x25:
    case 0x26:
    case 0x27:
    case 0x28:
    case 0x29:
    case 0x2A:
    case 0x2B:
    case 0x30:
    case 0x31:
    case 0x32:
    case 0x33:
    case 0x40:
    case 0x50:
    case 0x60:
    case 0x72:
        return 1;
    case 0x16:
    case 0x18:
        return 16;
    case 0x17:
    case 0x19:
        return 12;
    case 0x1A:
        return 9;
    case 0x1B:
    case 0x1C:
    case 0x70:
        return 3;
    case 0x23:
    case 0x71:
        return 2;
    case 0x34:
        return 32;
    default:
        return 0;
    }
}

/* Shared command bodies (hot-path Defect 5): execute_body and the hot
 * decode dispatch call these, so each semantic has exactly one
 * implementation and the fast path cannot drift from the slow path. */
static void set_color_word(uint32_t v) {
    s_color_gpu = s_color_pending = false;
    s_color = (uint16_t)(v & 0x7FFF);
    update_color_rgba();
}

static void begin_primitive_word(uint32_t v) {
    if (s_rec.active) {
        rec_primitive_start();
    }
    if (s_attr != s_attr_pending) {
        if ((s_attr ^ s_attr_pending) & 0xFu) {
            normals_changed(); /* light enables: all shade() reads of attr */
        }
        s_attr = s_attr_pending;
        material_changed();
        update_color_rgba();
    }
    s_primitive = (int)(v & 3);
    s_in_begin = true;
    s_prim_count = 0;
    s_strip_parity = 0;
}

#ifdef KJ_G3_PROFILE
extern u64 svcGetSystemTick(void);
static u64 s_op_ticks[256];
static u32 s_op_calls[256];
static void execute_inner(unsigned op, const uint32_t *p);
static void execute(unsigned op, const uint32_t *p) {
    const u64 t0 = svcGetSystemTick();
    execute_inner(op, p);
    s_op_ticks[op & 255] += svcGetSystemTick() - t0;
    ++s_op_calls[op & 255];
}

void kj_g3_log_op_profile(void) {
    for (int i = 0; i < 256; ++i) {
        if (s_op_calls[i]) {
            NitroPort_Log("[g3prof] op %02x calls %lu ticks %llu (%llu/call)", i,
                          (unsigned long)s_op_calls[i], (unsigned long long)s_op_ticks[i],
                          (unsigned long long)(s_op_ticks[i] / s_op_calls[i]));
        }
    }
    memset(s_op_ticks, 0, sizeof(s_op_ticks));
    memset(s_op_calls, 0, sizeof(s_op_calls));
}

static void execute_inner(unsigned op, const uint32_t *p)
#else
void kj_g3_log_op_profile(void) {
}

static void execute(unsigned op, const uint32_t *p)
#endif
{
#ifndef HGSS_PROFILE_OFF
    ++s_stats.commands;
#endif
#ifdef KJ_G3_ZERO_TRACE
    {
        /* Diagnostics: report the first commands that leave a zero matrix. */
        static unsigned reported;
        static const kj_g3_mtx zero;
        const bool pos_was = memcmp(&s_pos, &zero, sizeof(zero)) == 0;
        const bool proj_was = memcmp(&s_proj, &zero, sizeof(zero)) == 0;
        execute_body(op, p);
        const bool pos_is = memcmp(&s_pos, &zero, sizeof(zero)) == 0;
        const bool proj_is = memcmp(&s_proj, &zero, sizeof(zero)) == 0;
        if (((pos_is && !pos_was) || (proj_is && !proj_was)) && reported < 64) {
            ++reported;
            NitroPort_Log("[g3zero] op %02x p0 %08lx mode %d sp %d -> pos %d proj %d (swap %lu)",
                          op, (unsigned long)p[0], s_mtx_mode, s_posvec_sp, pos_is, proj_is,
                          (unsigned long)s_stats.swaps);
        }
        return;
    }
}

static void execute_body(unsigned op, const uint32_t *p) {
#endif
    switch (op) {
    case 0x10:
        s_mtx_mode = (int)(p[0] & 3);
        break;
    case 0x11:
        /* MTX_PUSH takes no parameters; a zero-parameter caller may pass NULL. */
        stack_op(op, 0);
        break;
    case 0x12:
    case 0x13:
    case 0x14:
        stack_op(op, p[0]);
        break;
    case 0x15: {
        kj_g3_mtx m;
        kj_g3_mtx_identity(&m);
        load_matrix(&m);
        break;
    }
    case 0x16:
    case 0x17: {
        kj_g3_mtx m;
        read_matrix(&m, op, p);
        load_matrix(&m);
        break;
    }
    case 0x18:
    case 0x19:
    case 0x1A: {
        kj_g3_mtx m;
        read_matrix(&m, op, p);
        mult_matrix(&m, op);
        break;
    }
    case 0x1B:
        scale_matrix(p);
        break;
    case 0x1C:
        translate_matrix(p);
        break;
    case 0x20:
        set_color_word(p[0]);
        break;
    case 0x21:
        if ((s_tex_param >> 30) == 2) {
            const int32_t src[3] = {sign_bits(p[0], 10) * 8, sign_bits(p[0] >> 10, 10) * 8,
                                    sign_bits(p[0] >> 20, 10) * 8};
            s_texgen_pending[0] = src[0];
            s_texgen_pending[1] = src[1];
            s_texgen_pending[2] = src[2];
            s_texgen_pending[3] = s_texcoord_raw[0];
            s_texgen_pending[4] = s_texcoord_raw[1];
            s_texgen_pending[5] = 2;
            if (s_rec.active) {
                s_rec.texgen_pending = true;
            }
            texgen(src, 2);
        }
        if (s_attr & 0xF) {
            normal_color(p[0]);
        }
        break;
    case 0x22:
        s_texcoord_raw[0] = sign_bits(p[0], 16);
        s_texcoord_raw[1] = sign_bits(p[0] >> 16, 16);
        s_texgen_pending[0] = s_texcoord_raw[0];
        s_texgen_pending[1] = s_texcoord_raw[1];
        s_texgen_pending[2] = 0;
        s_texgen_pending[3] = s_texcoord_raw[0];
        s_texgen_pending[4] = s_texcoord_raw[1];
        s_texgen_pending[5] = (s_tex_param >> 30) == 1 ? 1 : 0;
        if (s_rec.active) {
            s_rec.texgen_pending = true;
        }
        if ((s_tex_param >> 30) == 1) {
            texgen(s_texcoord_raw, 1);
        } else {
            s_texcoord[0] = s_texcoord_raw[0];
            s_texcoord[1] = s_texcoord_raw[1];
        }
        break;
    case 0x23:
        s_coord[0] = (int16_t)sign_bits(p[0], 16);
        s_coord[1] = (int16_t)sign_bits(p[0] >> 16, 16);
        s_coord[2] = (int16_t)sign_bits(p[1], 16);
        submit_vertex();
        break;
    case 0x24:
        for (int i = 0; i < 3; ++i) {
            s_coord[i] = (int16_t)(sign_bits(p[0] >> (i * 10), 10) * 64);
        }
        submit_vertex();
        break;
    case 0x25:
        s_coord[0] = (int16_t)sign_bits(p[0], 16);
        s_coord[1] = (int16_t)sign_bits(p[0] >> 16, 16);
        submit_vertex();
        break;
    case 0x26:
        s_coord[0] = (int16_t)sign_bits(p[0], 16);
        s_coord[2] = (int16_t)sign_bits(p[0] >> 16, 16);
        submit_vertex();
        break;
    case 0x27:
        s_coord[1] = (int16_t)sign_bits(p[0], 16);
        s_coord[2] = (int16_t)sign_bits(p[0] >> 16, 16);
        submit_vertex();
        break;
    case 0x28:
        for (int i = 0; i < 3; ++i) {
            s_coord[i] = (int16_t)(s_coord[i] + sign_bits(p[0] >> (i * 10), 10));
        }
        submit_vertex();
        break;
    case 0x29:
        s_attr_pending = p[0];
        break;
    case 0x2A:
        if (s_tex_param != p[0]) {
            s_tex_param = p[0];
            material_changed();
        }
        break;
    case 0x2B:
        if (s_tex_pltt != (p[0] & 0x1FFF)) {
            s_tex_pltt = p[0] & 0x1FFF;
            material_changed();
        }
        break;
    case 0x30: {
        /* NNS re-sends the material per object: invalidate shading only on
         * a real change. */
        const uint16_t dif = (uint16_t)(p[0] & 0x7FFF), amb = (uint16_t)((p[0] >> 16) & 0x7FFF);
        if (dif != s_diffuse || amb != s_ambient) {
            s_diffuse = dif;
            s_ambient = amb;
            s_light_terms_dirty = 0xFu;
            normals_changed();
        }
        if (p[0] & 0x8000) {
            s_color_gpu = s_color_pending = false;
            s_color = s_diffuse;
            update_color_rgba();
        }
        break;
    }
    case 0x31: {
        const uint16_t spe = (uint16_t)(p[0] & 0x7FFF), emi = (uint16_t)((p[0] >> 16) & 0x7FFF);
        const bool shin = (p[0] & 0x8000) != 0;
        if (spe != s_specular || emi != s_emission || shin != s_use_shininess) {
            if (spe != s_specular) {
                s_light_terms_dirty = 0xFu;
            }
            s_specular = spe;
            s_emission = emi;
            s_use_shininess = shin;
            normals_changed();
        }
        break;
    }
    case 0x32: {
        const unsigned i = (p[0] >> 30) & 3;
        int32_t in[3];
        for (int j = 0; j < 3; ++j) {
            in[j] = sign_bits(p[0] >> (j * 10), 10) * 8;
        }
        int32_t dir[3];
        transform_vector(in, &s_vec, dir);
        if (dir[0] != s_light_dir[i][0] || dir[1] != s_light_dir[i][1] ||
            dir[2] != s_light_dir[i][2]) {
            s_light_dir[i][0] = dir[0];
            s_light_dir[i][1] = dir[1];
            s_light_dir[i][2] = dir[2];
            s_light_half[i][0] = dir[0] / 2;
            s_light_half[i][1] = dir[1] / 2;
            s_light_half[i][2] = (dir[2] - 4096) / 2;
            normals_changed();
        }
        break;
    }
    case 0x33: {
        const uint16_t c = (uint16_t)(p[0] & 0x7FFF);
        if (s_light_color[(p[0] >> 30) & 3] != c) {
            s_light_color[(p[0] >> 30) & 3] = c;
            s_light_terms_dirty |= 1u << ((p[0] >> 30) & 3u);
            normals_changed();
        }
        break;
    }
    case 0x34:
        if (memcmp(s_shininess, p, sizeof(s_shininess)) != 0) {
            memcpy(s_shininess, p, sizeof(s_shininess));
            normals_changed();
        }
        break;
    case 0x40:
        begin_primitive_word(p[0]);
        break;
    case 0x41:
        s_in_begin = false;
        break;
    case 0x50:
        swap_buffers(p[0]);
        break;
    case 0x60:
        if (s_viewport != p[0]) {
            s_viewport = p[0];
            material_changed();
        }
        break;
    case 0x70:
    case 0x71:
    case 0x72:
        execute_geometry_tests(op, p);
        break;
    default:
        break;
    }
}

extern u64 svcGetSystemTick(void);
static u32 s_fifo_words, s_direct_words;

/* Direct writes: parameters arrive one word per call. */
static unsigned s_direct_op;
static uint32_t s_direct_params[32];
static int s_direct_have;

void NitroPort_GxDirectWrite(int opcode, uint32_t value) {
    settle_state();
    const unsigned op = (unsigned)opcode & 0xFF;
    const int need = param_count(op);

#ifndef HGSS_PROFILE_OFF
    ++s_direct_words;
#endif
    if (need == 0) {
        execute(op, &value);
        return;
    }
    if (s_direct_op != op) {
        s_direct_op = op;
        s_direct_have = 0;
    }
    s_direct_params[s_direct_have++] = value;
    if (s_direct_have >= need) {
        execute(op, s_direct_params);
        s_direct_have = 0;
        s_direct_op = 0;
    }
}

/* Packed GXFIFO: a word of up to four opcodes (low byte first), then the
 * parameters of each in turn. */
static uint32_t s_fifo_cmds; /* remaining packed opcodes */
static int s_fifo_left;      /* opcodes left in the packed word */
static unsigned s_fifo_op;
static int s_fifo_need, s_fifo_have;
static uint32_t s_fifo_params[32];

static void fifo_command(unsigned op, const uint32_t *p);

static void fifo_next_command(void) {
    while (s_fifo_left > 0) {
        s_fifo_op = s_fifo_cmds & 0xFF;
        s_fifo_cmds >>= 8;
        --s_fifo_left;
        s_fifo_need = param_count(s_fifo_op);
        s_fifo_have = 0;
        if (s_fifo_need > 0) {
            return;
        }
        if (s_fifo_op != 0) {
            fifo_command(s_fifo_op, s_fifo_params);
        }
        if ((s_fifo_cmds & 0xFFFFFF) == 0) {
            /* the rest of the word is NOPs */
            s_fifo_left = 0;
        }
    }
    s_fifo_need = 0;
}

void NitroPort_GxFifoWord(uint32_t value) {
    settle_state();
    if (s_fifo_need > 0) {
        s_fifo_params[s_fifo_have++] = value;
        if (s_fifo_have >= s_fifo_need) {
            fifo_command(s_fifo_op, s_fifo_params);
            s_fifo_need = 0;
            fifo_next_command();
        }
        return;
    }
    s_fifo_cmds = value;
    s_fifo_left = 4;
    fifo_next_command();
}

#endif
