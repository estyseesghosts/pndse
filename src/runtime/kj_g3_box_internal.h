/*
 * kj_g3_box_internal.h: whole box tests in one call. Private to kj_g3.c.
 *
 * The games ask whether each map object is in view before they draw it, about
 * 70 times a picture in Goldenrod. The library does it with eight sends: the
 * 63-word global state, MTX_PUSH, MTX_SCALE, POLYGON_ATTR, BEGIN, END,
 * BOX_TEST and MTX_POP. Only the matrices matter to the answer, and the next
 * object's global state replaces everything the sends leave behind.
 *
 * So the answer is computed on local matrices, and the state is owed: it is
 * applied when something could see it, or dropped when a new global state
 * arrives first. The one trace not reproduced is the matrix that MTX_PUSH
 * leaves in the unused stack slot above the current level.
 */
#ifndef KJ_G3_BOX_INTERNAL_H
#define KJ_G3_BOX_INTERNAL_H

#include "kj_g3_decode_internal.h"

/* The words NNS_G3dGlbFlushP sends, and where the matrices are in them. */
#define KJ_G3_GLOBAL_WORDS 63u
#define KJ_G3_GLOBAL_FIRST_COMMANDS 0x17101610u /* MODE, LOAD_4x4, MODE, LOAD_4x3 */
#define KJ_G3_GLOBAL_LAST_COMMANDS 0x002A1B19u  /* MULT_4x3, SCALE, TEXIMAGE_PARAM */
#define KJ_G3_GLOBAL_PROJECTION 2u
#define KJ_G3_GLOBAL_CAMERA 19u
#define KJ_G3_GLOBAL_LAST 46u
#define KJ_G3_GLOBAL_BASE 47u
#define KJ_G3_GLOBAL_SCALE 59u

/* POLYGON_ATTR as both games' box tests set it: far clipping and one-dot
 * polygons on, both faces, light 0. */
#define KJ_G3_BOX_POLYGON_ATTR 0x30C1u

static void fifo_words_impl(const uint32_t *words, size_t count);

static bool s_state_owed;
static uint32_t s_owed_state[KJ_G3_GLOBAL_WORDS];

static __attribute__((noinline)) void apply_owed_state(void) {
    const uint32_t attr = KJ_G3_BOX_POLYGON_ATTR, triangles = 0;

    s_state_owed = false;
    fifo_words_impl(s_owed_state, KJ_G3_GLOBAL_WORDS);
    fifo_command(0x29, &attr);
    fifo_command(0x40, &triangles);
    fifo_command(0x41, &triangles);
}

/* Every entry point that changes or reads geometry state calls this first. */
static inline void settle_state(void) {
    if (__builtin_expect(s_state_owed, 0)) {
        apply_owed_state();
    }
}

/* A new global state replaces the owed one. */
static inline void settle_before_words(const uint32_t *words, size_t count) {
    if (__builtin_expect(s_state_owed, 0)) {
        if (count == KJ_G3_GLOBAL_WORDS && words[0] == KJ_G3_GLOBAL_FIRST_COMMANDS &&
            words[KJ_G3_GLOBAL_LAST] == KJ_G3_GLOBAL_LAST_COMMANDS) {
            s_state_owed = false;
        } else {
            apply_owed_state();
        }
    }
}

static bool scale_is_one(const uint32_t *scale) {
    return scale[0] == KJ_G3_FX_ONE && scale[1] == KJ_G3_FX_ONE && scale[2] == KJ_G3_FX_ONE;
}

/* The clip matrix the global state and then `scale` lead to, with the same
 * steps, and so the same rounding, as the commands take. */
static void global_state_clip(kj_g3_mtx *clip, const uint32_t *state, const uint32_t *scale) {
    kj_g3_mtx projection, position, base;

    read_matrix(&projection, 0x16, state + KJ_G3_GLOBAL_PROJECTION);
    read_matrix(&position, 0x17, state + KJ_G3_GLOBAL_CAMERA);
    read_matrix(&base, 0x19, state + KJ_G3_GLOBAL_BASE);
    if (kj_g3_mtx_is_rotation_identity(&base)) {
        const uint32_t *const translation = state + KJ_G3_GLOBAL_BASE + 9;

        if ((translation[0] | translation[1] | translation[2]) != 0) {
            translate_rows(&position, translation);
        }
    } else {
        kj_g3_mtx_mul_affine(&position, &base, &position, false);
    }
    if (!scale_is_one(state + KJ_G3_GLOBAL_SCALE)) {
        scale_rows(&position, state + KJ_G3_GLOBAL_SCALE);
    }
    if (!scale_is_one(scale)) {
        scale_rows(&position, scale);
    }
    kj_g3_mtx_mul(clip, &position, &projection);
}

/* The commands the direct test stands for, sent one after another. */
static int box_test_by_commands(const uint32_t *state, const uint32_t *scale,
                                const uint32_t *box) {
    const uint32_t attr = KJ_G3_BOX_POLYGON_ATTR, triangles = 0, one = 1;

    NitroPort_GxFifoWords(state, KJ_G3_GLOBAL_WORDS);
    fifo_command(0x11, &triangles);
    fifo_command(0x1B, scale);
    fifo_command(0x29, &attr);
    fifo_command(0x40, &triangles);
    fifo_command(0x41, &triangles);
    fifo_command(0x70, box);
    fifo_command(0x12, &one);
    return (get32(0x600) & 0x2u) != 0;
}

int NitroPort_GxBoxTest(const uint32_t *state, const uint32_t *scale, const uint32_t *box) {
    if (s_fifo_need > 0 || state[0] != KJ_G3_GLOBAL_FIRST_COMMANDS ||
        state[KJ_G3_GLOBAL_LAST] != KJ_G3_GLOBAL_LAST_COMMANDS || s_posvec_sp >= 30) {
        return box_test_by_commands(state, scale, box);
    }

    kj_g3_mtx clip;
    global_state_clip(&clip, state, scale);
    report_box_test(box_outside(&clip, box));
    const int visible = (get32(0x600) & 0x2u) != 0;
#ifdef KJ_DL_VERIFY
    kj_g3_frame *const frame = &build()->frame;
    const uint32_t tests = frame->box_tests, culled = frame->box_culled;
    const uint32_t culled_far = frame->box_culled_far;
    if (box_test_by_commands(state, scale, box) != visible) {
        NitroPort_Log("[dlverify] MISMATCH direct box test");
    }
    frame->box_tests = tests; /* one question, asked twice */
    frame->box_culled = culled;
    frame->box_culled_far = culled_far;
#endif
    memcpy(s_owed_state, state, sizeof(s_owed_state));
    s_state_owed = true;
    return visible;
}

void NitroPort_GxCommands(uint32_t op, const uint32_t *args, uint32_t num) {
    settle_state();
#ifndef HGSS_PROFILE_OFF
    s_fifo_words += num + 1u;
    ++s_fifo_calls;
#endif
    if (s_param_count[0x16] == 0) {
        build_param_table();
    }
    if (s_fifo_need == 0) {
        for (;;) {
            uint32_t params = 0;
            for (uint32_t ops = op; ops != 0; ops >>= 8) {
                params += s_param_count[ops & 0xFFu];
            }
            if (params > num) {
                break;
            }
            num -= params;
            for (uint32_t ops = op; ops != 0; ops >>= 8) {
                const unsigned command = ops & 0xFFu;

                if (command != 0) {
                    fifo_command(command, args);
                    args += s_param_count[command];
                }
            }
            if (num == 0) {
                return;
            }
            op = *args++;
            --num;
        }
    }
    /* Parameters still to come: the word decoder keeps the place. */
    NitroPort_GxFifoWord(op);
    for (uint32_t i = 0; i < num; ++i) {
        NitroPort_GxFifoWord(args[i]);
    }
}

#endif
