/*
 * kj_g3_cull_test.c: the box classification against all eight corners in
 * 128-bit arithmetic. It may be unsure, but only when a corner is within the
 * rounding error of a plane, and it must never be wrong.
 */
#include "kj_g3_cull.h"

#include <stdio.h>
#include <stdlib.h>

static uint32_t s_seed = 1;

static uint32_t next_random(void) {
    s_seed = s_seed * 1664525u + 1013904223u;
    return (s_seed >> 16) | (s_seed << 16);
}

/* The class when every plane is moved outwards by `slack` doubled units. */
static int corner_reference(int64_t planes[4][4], const __int128 slack[4], const int16_t lo[3],
                            const int16_t hi[3]) {
    int result = 1;
    for (unsigned p = 0; p < 4; ++p) {
        unsigned outside = 0;
        for (unsigned corner = 0; corner < 8; ++corner) {
            __int128 d = (__int128)planes[p][3] * KJ_G3_FX_ONE;
            for (unsigned i = 0; i < 3; ++i) {
                d += (__int128)planes[p][i] * ((corner >> i) & 1u ? hi[i] : lo[i]);
            }
            outside += 2 * d + slack[p] < 0;
        }
        if (outside == 8) {
            return -1;
        }
        if (outside != 0) {
            result = 0;
        }
    }
    return result;
}

/* Twice the documented error, in the plane's own units: the rounding itself
 * and the margin that allows for it. */
static __int128 plane_slack(const int64_t plane[4]) {
    int64_t largest = 0;
    __int128 unit = 1;
    for (unsigned i = 0; i < 3; ++i) {
        largest = llabs(plane[i]) > largest ? llabs(plane[i]) : largest;
    }
    while (largest / (int64_t)unit >= KJ_G3_PLANE_COEF_MAX) {
        unit *= 2;
    }
    return unit * (2 * KJ_G3_PLANE_ERROR + 1);
}

int main(void) {
    static const __int128 none[4] = {0};
    unsigned seen[3] = {0}, unsure = 0;
    for (unsigned n = 0; n < 600000; ++n) {
        int64_t exact[4][4];
        kj_g3_plane planes[4];
        __int128 out[4], in[4];
        int16_t lo[3], hi[3];
        for (unsigned i = 0; i < 3; ++i) {
            const int16_t a = n % 7u == 0 ? INT16_MIN : (int16_t)next_random();
            const int16_t b = n % 7u == 0 ? INT16_MAX : (int16_t)next_random();
            lo[i] = a < b ? a : b;
            hi[i] = n % 5u == 0 ? lo[i] : (a < b ? b : a);
        }
        const unsigned shift = n % 34u; /* coefficient width: 2 to 35 bits */
        for (unsigned p = 0; p < 4; ++p) {
            for (unsigned i = 0; i < 4; ++i) {
                const uint64_t bits = ((uint64_t)next_random() << 32) | next_random();
                exact[p][i] = (int64_t)bits >> (62u - shift);
            }
            if (n % 3u == 0) { /* bias towards boxes in front of every plane */
                exact[p][3] = llabs(exact[p][3]) * 8;
            }
        }
        if (n % 1000u == 0) {
            exact[n % 4u][n % 3u] = n % 2000u ? INT32_MAX : -(int64_t)INT32_MAX - 1;
        }
        if (n % 4u == 1) { /* planes that touch a corner of the box, give or take a little */
            for (unsigned p = 0; p < 4; ++p) {
                uint32_t corner = next_random();
                __int128 d = 0;
                for (unsigned i = 0; i < 3; ++i) {
                    if (n % 8u == 1) { /* the farthest corner: the one that decides */
                        corner = (corner & ~(1u << i)) | (exact[p][i] >= 0 ? 1u << i : 0u);
                    }
                    d += (__int128)exact[p][i] * ((corner >> i) & 1u ? hi[i] : lo[i]);
                }
                exact[p][3] = (int64_t)(-d / KJ_G3_FX_ONE);
                exact[p][3] += (int64_t)(plane_slack(exact[p]) / (2 * KJ_G3_FX_ONE)) *
                               ((int64_t)(next_random() % 257u) - 128) / 128;
            }
        }
        for (unsigned p = 0; p < 4; ++p) {
            kj_g3_plane_prepare(&planes[p], exact[p]);
            out[p] = plane_slack(exact[p]);
            in[p] = -out[p];
        }
        const int got = kj_g3_planes_classify(planes, lo, hi);
        const int want = corner_reference(exact, none, lo, hi);
        const bool close = (want == -1 && corner_reference(exact, out, lo, hi) != -1) ||
                           (want == 1 && corner_reference(exact, in, lo, hi) != 1);
        if (got != want && !(got == 0 && close)) {
            fprintf(stderr, "FAIL case %u: got %d, want %d\n", n, got, want);
            return EXIT_FAILURE;
        }
        unsure += got != want && shift > 12;
        ++seen[got + 1];
    }
    if (seen[0] == 0 || seen[1] == 0 || seen[2] == 0) {
        fprintf(stderr, "FAIL: a result was never exercised\n");
        return EXIT_FAILURE;
    }
    printf("PASS kj_g3_cull: never wrong, %u outside %u inside, unsure with wide planes %u\n",
           seen[0], seen[2], unsure);
    return EXIT_SUCCESS;
}
