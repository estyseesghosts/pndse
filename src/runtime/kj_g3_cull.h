/*
 * kj_g3_cull.h: classify an object-space box against the picture's side
 * planes. Private to engine/src/runtime; it references no live G3 state, so the
 * host tests can compare it with a plain corner test.
 *
 * The answer only decides whether work can be skipped, so it may be unsure
 * but never wrong. That allows 13-bit plane coefficients, whose sums fit in
 * 32 bits: the ARM11 does those multiplies several times faster than the
 * 64-bit ones an exact answer takes.
 */
#ifndef KJ_G3_CULL_H
#define KJ_G3_CULL_H

#include "kj_g3_matrix.h"

#include <stdbool.h>
#include <stdint.h>

#define KJ_G3_PLANE_COEF_MAX 4096
/* Distances are doubled to stay integral, so a coordinate counts as up to
 * 2^16. Half a unit of rounding in each of three coefficients is then
 * 3 * 2^15; the offset's own rounding adds less than 1. */
#define KJ_G3_PLANE_ERROR (3 * 32768 + 1)
/* More than the other three terms and the error together can reach
 * (3 * 2^12 * 2^16), so an offset can be clamped here: it decides the sign
 * either way, and the sum still fits in 32 bits. */
#define KJ_G3_PLANE_OFFSET_MAX (1 << 30)

typedef struct kj_g3_plane {
    int32_t coef[3];
    int32_t offset;
    int32_t magnitude[3]; /* the absolute coefficients */
} kj_g3_plane;

/* `exact` . (x, y, z, 1) >= 0 is inside, coordinates in 1/4096. */
static inline void kj_g3_plane_prepare(kj_g3_plane *plane, const int64_t exact[4]) {
    int64_t largest = 0;
    unsigned shift = 0;

    for (unsigned i = 0; i < 3; ++i) {
        const int64_t magnitude = exact[i] < 0 ? -exact[i] : exact[i];
        largest = magnitude > largest ? magnitude : largest;
    }
    while ((largest >> shift) >= KJ_G3_PLANE_COEF_MAX) {
        ++shift;
    }
    const int64_t half = shift != 0 ? (int64_t)1 << (shift - 1u) : 0;
    for (unsigned i = 0; i < 3; ++i) {
        plane->coef[i] = (int32_t)((exact[i] + half) >> shift);
        plane->magnitude[i] = plane->coef[i] < 0 ? -plane->coef[i] : plane->coef[i];
    }
    int64_t offset = (exact[3] * (2 * KJ_G3_FX_ONE)) >> shift;
    if (offset > KJ_G3_PLANE_OFFSET_MAX) {
        offset = KJ_G3_PLANE_OFFSET_MAX;
    } else if (offset < -KJ_G3_PLANE_OFFSET_MAX) {
        offset = -KJ_G3_PLANE_OFFSET_MAX;
    }
    plane->offset = (int32_t)offset;
}

/* -1: the box is wholly outside one plane; 1: wholly inside all four;
 * 0: it straddles, or is too close to a plane to tell. The nearest and the
 * farthest corner are the centre's distance plus and minus the extent's. */
static inline int kj_g3_planes_classify(const kj_g3_plane planes[4], const int16_t lo[3],
                                        const int16_t hi[3]) {
    const int32_t c0 = lo[0] + hi[0], c1 = lo[1] + hi[1], c2 = lo[2] + hi[2];
    const int32_t e0 = hi[0] - lo[0], e1 = hi[1] - lo[1], e2 = hi[2] - lo[2];
    int result = 1;

    for (const kj_g3_plane *p = planes; p != planes + 4; ++p) {
        const int32_t centre = p->coef[0] * c0 + p->coef[1] * c1 + p->coef[2] * c2 + p->offset;
        const int32_t extent = p->magnitude[0] * e0 + p->magnitude[1] * e1 + p->magnitude[2] * e2;

        if (centre + extent < -KJ_G3_PLANE_ERROR) {
            return -1;
        }
        if (centre - extent < KJ_G3_PLANE_ERROR) {
            result = 0;
        }
    }
    return result;
}

#endif
