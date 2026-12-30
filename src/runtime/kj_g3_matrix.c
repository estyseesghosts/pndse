/*
 * kj_g3_matrix.c: matrix products used by the DS geometry engine.
 *
 * Kept separate from kj_g3.c because these functions operate only on their
 * arguments. The command handlers, matrix stacks and hot vertex work remain
 * in kj_g3.c; see the ownership note there.
 */

#include "kj_g3_matrix.h"

#include <string.h>

void kj_g3_mtx_identity(kj_g3_mtx *m) {
    memset(m, 0, sizeof(*m));
    m->m[0][0] = m->m[1][1] = m->m[2][2] = m->m[3][3] = KJ_G3_FX_ONE;
}

/* Unrolled so GCC emits one SMULL and three SMLAL per output instead of a
 * four-iteration inner loop. Unsigned accumulation wraps modulo 2^64; the
 * low 32 bits of the result are bits 12..43 of that sum, matching the
 * baseline's 64-bit accumulation and >> 12 for every input, including
 * projective matrices. The result is staged in r so out may alias a or b. */
static inline int32_t kj_g3_dot4(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t b0,
                                 int32_t b1, int32_t b2, int32_t b3) {
    uint64_t acc = (uint64_t)((int64_t)a0 * b0);
    acc += (uint64_t)((int64_t)a1 * b1);
    acc += (uint64_t)((int64_t)a2 * b2);
    acc += (uint64_t)((int64_t)a3 * b3);
    return (int32_t)(uint32_t)(acc >> 12);
}

void kj_g3_mtx_mul(kj_g3_mtx *out, const kj_g3_mtx *a, const kj_g3_mtx *b) {
    kj_g3_mtx r;
    for (int i = 0; i < 4; ++i) {
        const int32_t a0 = a->m[i][0];
        const int32_t a1 = a->m[i][1];
        const int32_t a2 = a->m[i][2];
        const int32_t a3 = a->m[i][3];
        r.m[i][0] = kj_g3_dot4(a0, a1, a2, a3, b->m[0][0], b->m[1][0], b->m[2][0], b->m[3][0]);
        r.m[i][1] = kj_g3_dot4(a0, a1, a2, a3, b->m[0][1], b->m[1][1], b->m[2][1], b->m[3][1]);
        r.m[i][2] = kj_g3_dot4(a0, a1, a2, a3, b->m[0][2], b->m[1][2], b->m[2][2], b->m[3][2]);
        r.m[i][3] = kj_g3_dot4(a0, a1, a2, a3, b->m[0][3], b->m[1][3], b->m[2][3], b->m[3][3]);
    }
    *out = r;
}

/* Preserve the single fixed-point rounding after each dot product, including
 * projective right operands. Repeated base transforms need 36/48 products
 * instead of 64, before the identity/translation fast paths in kj_g3.c.
 * See Coffeepot cpu-optimization.md: reduce integer work before using SIMD. */
void kj_g3_mtx_mul_affine(kj_g3_mtx *out, const kj_g3_mtx *a, const kj_g3_mtx *b,
                          bool rotation_only) {
    kj_g3_mtx r;
    const unsigned rows = rotation_only ? 3u : 4u;
    for (unsigned i = 0; i < rows; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            int64_t acc = (int64_t)a->m[i][0] * b->m[0][j] + (int64_t)a->m[i][1] * b->m[1][j] +
                          (int64_t)a->m[i][2] * b->m[2][j];
            if (i == 3) {
                acc += (int64_t)KJ_G3_FX_ONE * b->m[3][j];
            }
            r.m[i][j] = (int32_t)(acc >> 12);
        }
    }
    if (rotation_only) {
        memcpy(r.m[3], b->m[3], sizeof(r.m[3]));
    }
    *out = r;
}

bool kj_g3_mtx_is_rotation_identity(const kj_g3_mtx *m) {
    return m->m[0][0] == KJ_G3_FX_ONE && m->m[1][1] == KJ_G3_FX_ONE && m->m[2][2] == KJ_G3_FX_ONE &&
           m->m[0][1] == 0 && m->m[0][2] == 0 && m->m[1][0] == 0 && m->m[1][2] == 0 &&
           m->m[2][0] == 0 && m->m[2][1] == 0;
}
