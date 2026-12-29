/*
 * kj_g3_stacks_internal.h: the matrices, their stacks and the matrix commands.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_STACKS_INTERNAL_H
#define KJ_G3_STACKS_INTERNAL_H

#include "kj_g3_internal.h"

/* ------------------------------------------------------------- matrices */

#define POSVEC_STACK 32

static kj_g3_mtx s_proj, s_pos, s_vec, s_tex;
static kj_g3_mtx s_proj_stack[1], s_tex_stack[1];
static kj_g3_mtx s_pos_stack[POSVEC_STACK], s_vec_stack[POSVEC_STACK];
static int s_proj_sp, s_tex_sp, s_posvec_sp;
static int s_mtx_mode;
static bool s_stack_error;
static kj_g3_mtx s_clip;
static bool s_clip_dirty = true;
static uint32_t s_clip_version = 1; /* bumps on every clip change */

#ifndef HGSS_PROFILE_OFF
/* Reason the clip was last dirtied: 0 none, 1 restore, 2 mutate, 3 proj,
 * 4 snapshot. clip_matrix() attributes the multiply and clears the reason. */
enum {
    CLIP_REASON_NONE = 0,
    CLIP_REASON_RESTORE = 1,
    CLIP_REASON_MUTATE = 2,
    CLIP_REASON_PROJ = 3,
    CLIP_REASON_SNAPSHOT = 4
};
static int s_clip_reason;

static void note_clip_dirty(int reason) {
    if (s_clip_dirty && s_clip_reason == CLIP_REASON_RESTORE) {
        ++s_work.restore_unread;
    }
    s_clip_reason = reason;
}
#endif

static void normals_changed(void);
static void vec_changed(void);

/*
 * A skinned model restores a bone's matrix before nearly every vertex, and
 * the same few bones again and again. Each position stack slot therefore
 * remembers the frame matrix id its matrix times the current projection was
 * given, so that a restore can name that id instead of multiplying again and
 * filing an equal matrix as a new one.
 *
 * An id holds only while its epoch is the current one: a new projection, a
 * new picture (the ids start again) or a change of what is captured ends the
 * epoch. Writing a slot forgets its id. s_pos_slot is the slot s_pos was
 * restored from, or NO_SLOT once s_pos may differ from it.
 *
 * Each slot also keeps the clip product (position times projection) last
 * computed for its content under that epoch. A restore whose slot tag
 * matches copies those bits instead of leaving the product to be multiplied
 * again. Writing a slot drops its tag, except while the clip matrix is
 * current: then that matrix is the product for exactly the stored contents.
 * The epoch moves in matrix_ids_changed(), which every projection change or
 * other clip-affecting state change reaches.
 */
#define NO_SLOT (-1)

static uint32_t s_slot_matrix_id[POSVEC_STACK];
static uint32_t s_slot_matrix_epoch[POSVEC_STACK]; /* 0: no id */
static kj_g3_mtx s_slot_clip[POSVEC_STACK];
static uint32_t s_slot_clip_epoch[POSVEC_STACK]; /* 0: no cached clip */
static uint32_t s_matrix_epoch = 1;
static int s_pos_slot = NO_SLOT;

/*
 * Models with a position scale send MTX_SCALE after each of those restores,
 * always by the same factors, so the matrix drawn with is never the slot's
 * own and the ids above never apply. Black's title screen restores 30 bones
 * about 690 times a frame this way. Each slot therefore also remembers the
 * id and the culling planes of its matrix scaled by the last factors used.
 *
 * Both hold for one epoch, as above. Writing the slot or scaling it by other
 * factors forgets them. s_scaled_slot is the slot whose scaled matrix s_pos
 * is, or NO_SLOT once s_pos may differ from it.
 */
typedef struct scaled_slot {
    uint32_t scale[3];
    uint32_t matrix_id;
    uint32_t matrix_epoch; /* 0: no id */
    uint32_t planes_epoch; /* 0: no planes */
    uint32_t planes_view_gen;
    kj_g3_plane planes[4];
} scaled_slot;

static scaled_slot s_scaled[POSVEC_STACK];
static int s_scaled_slot = NO_SLOT;

static void forget_scaled_slot(unsigned i) {
    s_scaled[i].matrix_epoch = 0;
    s_scaled[i].planes_epoch = 0;
}

static void matrix_ids_changed(void) {
    if (++s_matrix_epoch == 0) {
        memset(s_slot_matrix_epoch, 0, sizeof(s_slot_matrix_epoch));
        memset(s_slot_clip_epoch, 0, sizeof(s_slot_clip_epoch));
        for (unsigned i = 0; i < POSVEC_STACK; ++i) {
            forget_scaled_slot(i);
        }
        s_matrix_epoch = 1;
    }
}

/* Every change of the position or projection matrix ends here. The matrix
 * commands reach the projection in mode 0 only; other writers of it call
 * matrix_ids_changed() themselves. Kept out of line: the ports' hot_order.ld
 * places it beside its callers. */
static __attribute__((noinline)) void clip_changed(void) {
    s_clip_dirty = true;
    ++s_clip_version;
    s_pos_slot = NO_SLOT;
    s_scaled_slot = NO_SLOT;
    if (s_mtx_mode == 0) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.epoch_bump_mode0;
        ++s_work.epoch_bump_total;
#endif
        matrix_ids_changed();
    }
}

static void cache_slot_clip(unsigned i) {
    s_slot_clip[i] = s_clip;
    s_slot_clip_epoch[i] = s_matrix_epoch;
}

static void store_slot(unsigned i) {
    s_pos_stack[i] = s_pos;
    s_vec_stack[i] = s_vec;
    s_slot_matrix_epoch[i] = 0;
    forget_scaled_slot(i);
    if (s_scaled_slot == (int)i) {
        s_scaled_slot = NO_SLOT; /* s_pos is now the slot's own matrix */
    }
    if (s_clip_dirty) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.clip_memo_store_drop;
#endif
        s_slot_clip_epoch[i] = 0;
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_work.clip_memo_store_fill;
#endif
        cache_slot_clip(i);
    }
}

static void use_slot_matrix_id(unsigned i);
static void use_scaled_slot(unsigned i, const uint32_t *scale);

static void restore_slot(unsigned i) {
#ifndef HGSS_PROFILE_OFF
    if (memcmp(&s_pos, &s_pos_stack[i], sizeof(s_pos)) == 0 &&
        memcmp(&s_vec, &s_vec_stack[i], sizeof(s_vec)) == 0) {
        ++s_work.restore_noop;
    }
#endif
    s_pos = s_pos_stack[i];
    s_vec = s_vec_stack[i];
#ifndef HGSS_PROFILE_OFF
    note_clip_dirty(CLIP_REASON_RESTORE);
#endif
    clip_changed();
    vec_changed();
    if (s_slot_clip_epoch[i] == s_matrix_epoch) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.clip_memo_hits;
        s_clip_reason = CLIP_REASON_NONE;
#endif
        s_clip = s_slot_clip[i];
        s_clip_dirty = false;
    }
#ifndef HGSS_PROFILE_OFF
    else {
        ++s_work.clip_memo_miss;
    }
#endif
    use_slot_matrix_id(i);
}

static const kj_g3_mtx *clip_matrix(void) {
    if (s_clip_dirty) {
        kj_g3_mtx_mul(&s_clip, &s_pos, &s_proj);
        s_clip_dirty = false;
#ifndef HGSS_PROFILE_OFF
        switch (s_clip_reason) {
        case CLIP_REASON_RESTORE:
            ++s_work.mul_reason_restore;
            break;
        case CLIP_REASON_MUTATE:
            ++s_work.mul_reason_mutate;
            break;
        case CLIP_REASON_PROJ:
            ++s_work.mul_reason_proj;
            break;
        case CLIP_REASON_SNAPSHOT:
            ++s_work.mul_reason_snapshot;
            break;
        default:
            ++s_work.mul_reason_none;
            break;
        }
        s_clip_reason = CLIP_REASON_NONE;
#endif
        if (s_pos_slot != NO_SLOT) {
#ifndef HGSS_PROFILE_OFF
            ++s_work.clip_memo_clip_fill;
#endif
            cache_slot_clip((unsigned)s_pos_slot);
        }
    }
    return &s_clip;
}

/* The matrix MTX_LOAD/MULT/SCALE/TRANS act on, for mode 0/1/3. */
static kj_g3_mtx *selected(void) {
    switch (s_mtx_mode) {
    case 0:
        return &s_proj;
    case 3:
        return &s_tex;
    default:
        return &s_pos;
    }
}

static void read_matrix(kj_g3_mtx *m, unsigned op, const uint32_t *p) {
    kj_g3_mtx_identity(m);
    if (op == 0x16 || op == 0x18) {
        for (int i = 0; i < 16; ++i) {
            m->m[i / 4][i % 4] = (int32_t)p[i];
        }
    } else if (op == 0x17 || op == 0x19) {
        for (int i = 0; i < 12; ++i) {
            m->m[i / 3][i % 3] = (int32_t)p[i];
        }
    } else { /* 0x1A: 3x3 */
        for (int i = 0; i < 9; ++i) {
            m->m[i / 3][i % 3] = (int32_t)p[i];
        }
    }
}

static void load_matrix(const kj_g3_mtx *m) {
#ifndef HGSS_PROFILE_OFF
    if (s_mtx_mode == 0) {
        if (memcmp(m, &s_proj, sizeof(s_proj)) == 0) {
            ++s_work.proj_write_same;
        } else {
            ++s_work.proj_write_diff;
        }
    }
#endif
    if (s_mtx_mode == 2) {
        s_pos = *m;
        s_vec = *m;
        vec_changed();
    } else {
        *selected() = *m;
    }
    if (s_mtx_mode != 3) {
#ifndef HGSS_PROFILE_OFF
        note_clip_dirty(CLIP_REASON_MUTATE);
#endif
        clip_changed();
    }
}

static void translate_matrix(const uint32_t *p);

static void mult_matrix(const kj_g3_mtx *m, unsigned op) {
    if (op == 0x1A && kj_g3_mtx_is_rotation_identity(m)) {
        return;
    }
    if (op == 0x19 && kj_g3_mtx_is_rotation_identity(m)) {
        const uint32_t translation[3] = {(uint32_t)m->m[3][0], (uint32_t)m->m[3][1],
                                         (uint32_t)m->m[3][2]};
        translate_matrix(translation);
        return;
    }
    if (s_mtx_mode == 2) {
        if (op == 0x18) {
            kj_g3_mtx_mul(&s_pos, m, &s_pos);
            kj_g3_mtx_mul(&s_vec, m, &s_vec);
        } else {
            kj_g3_mtx_mul_affine(&s_pos, m, &s_pos, op == 0x1A);
            kj_g3_mtx_mul_affine(&s_vec, m, &s_vec, op == 0x1A);
        }
        vec_changed();
    } else {
        kj_g3_mtx *t = selected();
        if (op == 0x18) {
            kj_g3_mtx_mul(t, m, t);
        } else {
            kj_g3_mtx_mul_affine(t, m, t, op == 0x1A);
        }
    }
    if (s_mtx_mode != 3) {
#ifndef HGSS_PROFILE_OFF
        note_clip_dirty(CLIP_REASON_MUTATE);
#endif
        clip_changed();
    }
}

/* MTX_SCALE: S * M with S = diag(sx, sy, sz, 1) scales rows 0-2 of M; the
 * full product's other terms are exact multiples of 4096 (identical after
 * >> 12). Mode 2 scales the position matrix only (GBATEK). 12 products
 * instead of 64 (O3DS: 1.1 ms per game frame, o3ds-log-0). */
static void scale_rows(kj_g3_mtx *t, const uint32_t *p) {
    for (int i = 0; i < 3; ++i) {
        const int64_t f = (int32_t)p[i];
        for (int j = 0; j < 4; ++j) {
            t->m[i][j] = (int32_t)((f * t->m[i][j]) >> 12);
        }
    }
}

static void scale_matrix(const uint32_t *p) {
    if (p[0] == KJ_G3_FX_ONE && p[1] == KJ_G3_FX_ONE && p[2] == KJ_G3_FX_ONE) {
        return;
    }
    const int slot = s_pos_slot;
    scale_rows(s_mtx_mode == 2 ? &s_pos : selected(), p);
    if (s_mtx_mode != 3) {
#ifndef HGSS_PROFILE_OFF
        note_clip_dirty(CLIP_REASON_MUTATE);
#endif
        clip_changed();
        if (s_mtx_mode != 0 && slot != NO_SLOT) {
            use_scaled_slot((unsigned)slot, p);
        }
    }
}

/* MTX_TRANS: T * M changes row 3 only: row3 = t . rows0-2 + row3. */
static void translate_rows(kj_g3_mtx *t, const uint32_t *p) {
    for (int j = 0; j < 4; ++j) {
        /* Unsigned wrapping matches kj_g3_dot4: four 20.12 products can
         * exceed INT64_MAX, and only bits 12..43 of the sum are kept. */
        const uint64_t acc = (uint64_t)((int64_t)(int32_t)p[0] * t->m[0][j]) +
                             (uint64_t)((int64_t)(int32_t)p[1] * t->m[1][j]) +
                             (uint64_t)((int64_t)(int32_t)p[2] * t->m[2][j]) +
                             (uint64_t)((int64_t)4096 * t->m[3][j]);
        t->m[3][j] = (int32_t)(uint32_t)(acc >> 12);
    }
}

static void translate_matrix(const uint32_t *p) {
    if ((p[0] | p[1] | p[2]) == 0) {
        return;
    }
    if (s_mtx_mode == 2) {
        translate_rows(&s_pos, p);
        translate_rows(&s_vec, p); /* row 3 of the vector matrix: lighting never reads it */
    } else {
        translate_rows(selected(), p);
    }
    if (s_mtx_mode != 3) {
#ifndef HGSS_PROFILE_OFF
        note_clip_dirty(CLIP_REASON_MUTATE);
#endif
        clip_changed();
    }
}

#ifdef KJ_G3_ZERO_TRACE
static void execute_body(unsigned op, const uint32_t *p);
#endif

static void stack_op(unsigned op, uint32_t param) {
    if (s_mtx_mode == 0) {
        switch (op) {
        case 0x11:
            if (s_proj_sp >= 1) {
                s_stack_error = true;
            }
            s_proj_stack[0] = s_proj;
            s_proj_sp = 1;
            break;
        case 0x12:
            s_proj_sp = 0;
            s_proj = s_proj_stack[0];
#ifndef HGSS_PROFILE_OFF
            note_clip_dirty(CLIP_REASON_PROJ);
#endif
            clip_changed();
            break;
        case 0x13:
            s_proj_stack[0] = s_proj;
            break;
        case 0x14:
            s_proj = s_proj_stack[0];
#ifndef HGSS_PROFILE_OFF
            note_clip_dirty(CLIP_REASON_PROJ);
#endif
            clip_changed();
            break;
        }
        return;
    }
    if (s_mtx_mode == 3) {
        switch (op) {
        case 0x11:
        case 0x13:
            s_tex_stack[0] = s_tex;
            s_tex_sp = 1;
            break;
        case 0x12:
        case 0x14:
            s_tex = s_tex_stack[0];
            s_tex_sp = 0;
            break;
        }
        return;
    }
    switch (op) {
    case 0x11: /* PUSH */
#ifndef HGSS_PROFILE_OFF
        ++s_work.stackop_push;
#endif
        if (s_posvec_sp >= 31) {
            s_stack_error = true;
        }
        store_slot((unsigned)s_posvec_sp & 31u);
        s_posvec_sp = (s_posvec_sp + 1) & 63;
        break;
    case 0x12: { /* POP n (signed 6 bit) */
#ifndef HGSS_PROFILE_OFF
        ++s_work.stackop_pop;
#endif
        s_posvec_sp = (s_posvec_sp - sign_bits(param, 6)) & 63;
        if (s_posvec_sp >= 31) {
            s_stack_error = true;
        }
        restore_slot((unsigned)s_posvec_sp & 31u);
        break;
    }
    case 0x13: { /* STORE */
#ifndef HGSS_PROFILE_OFF
        ++s_work.stackop_store;
#endif
        const unsigned i = param & 31;
        if (i == 31) {
            s_stack_error = true;
        }
        store_slot(i);
        break;
    }
    case 0x14: { /* RESTORE */
#ifndef HGSS_PROFILE_OFF
        ++s_work.stackop_restore;
#endif
        const unsigned i = param & 31;
        if (i == 31) {
            s_stack_error = true;
        }
        restore_slot(i);
        break;
    }
    }
}

#endif
