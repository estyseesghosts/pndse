/* Direct checks for the pure fixed-point matrix support split out of
 * kj_g3.c (cleanup task 15). The geometry differential suite still covers
 * the same helpers through real command streams. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kj_g3_matrix.h"

static void test_identity_and_multiply(void) {
    kj_g3_mtx a, b, out;
    kj_g3_mtx_identity(&a);
    kj_g3_mtx_identity(&b);
    a.m[0][3] = 3 * KJ_G3_FX_ONE;
    a.m[1][3] = -2 * KJ_G3_FX_ONE;
    kj_g3_mtx_mul(&out, &a, &b);
    assert(memcmp(&out, &a, sizeof(out)) == 0);
    kj_g3_mtx_mul(&out, &b, &a);
    assert(memcmp(&out, &a, sizeof(out)) == 0);
}

static void test_affine_matches_full(void) {
    kj_g3_mtx rotation, translation, full, affine, affine_rot;
    kj_g3_mtx_identity(&rotation);
    rotation.m[0][0] = 3328; /* cos(0.4) in 20.12 */
    rotation.m[0][2] = -1536;
    rotation.m[2][0] = 1536;
    rotation.m[2][2] = 3328;
    kj_g3_mtx_identity(&translation);
    translation.m[3][0] = 5 * KJ_G3_FX_ONE;
    translation.m[3][1] = -7 * KJ_G3_FX_ONE;
    translation.m[3][2] = 11 * KJ_G3_FX_ONE;

    kj_g3_mtx_mul(&full, &rotation, &translation);
    kj_g3_mtx_mul_affine(&affine, &rotation, &translation, false);
    assert(memcmp(&full, &affine, sizeof(full)) == 0);

    /* rotation_only ignores the left operand's bottom row and keeps b's. */
    kj_g3_mtx_mul_affine(&affine_rot, &rotation, &translation, true);
    assert(memcmp(affine_rot.m[3], translation.m[3], sizeof(affine_rot.m[3])) == 0);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            assert(affine_rot.m[i][j] == full.m[i][j]);
        }
    }
}

static void test_identity_rotation(void) {
    kj_g3_mtx m;
    kj_g3_mtx_identity(&m);
    assert(kj_g3_mtx_is_rotation_identity(&m));
    m.m[0][1] = 1;
    assert(!kj_g3_mtx_is_rotation_identity(&m));
    m.m[0][1] = 0;
    m.m[3][0] = 8 * KJ_G3_FX_ONE; /* translation is not part of the test */
    assert(kj_g3_mtx_is_rotation_identity(&m));
}

static void test_sign_and_vector(void) {
    assert(sign_bits(0x1FFu, 10) == 511);
    assert(sign_bits(0x200u, 10) == -512);
    assert(sign_bits(0x3FFu, 10) == -1);
    assert(sign_bits(0xFFFFu, 16) == -1);
    assert(sign_bits(0x7FFFu, 16) == 32767);
    assert(sign_bits(0xFFFF8000u, 16) == -32768);

    kj_g3_mtx m;
    kj_g3_mtx_identity(&m);
    m.m[0][0] = KJ_G3_FX_ONE / 2;
    m.m[1][1] = KJ_G3_FX_ONE * 2;
    const int32_t in[3] = {KJ_G3_FX_ONE, KJ_G3_FX_ONE, 0};
    int32_t out[3];
    transform_vector(in, &m, out);
    assert(out[0] == KJ_G3_FX_ONE / 2);
    assert(out[1] == KJ_G3_FX_ONE * 2);
    assert(out[2] == 0);
}

/* Reference product for all 32-bit inputs: sum the four products modulo
 * 2^64 with defined unsigned wraparound, then take bits 12..43, which is
 * what the baseline's 64-bit accumulation followed by >> 12 produced on
 * the target. */
static void mul_reference(kj_g3_mtx *out, const kj_g3_mtx *a, const kj_g3_mtx *b) {
    kj_g3_mtx r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            uint64_t acc = 0;
            for (int k = 0; k < 4; ++k) {
                acc += (uint64_t)((int64_t)a->m[i][k] * (int64_t)b->m[k][j]);
            }
            r.m[i][j] = (int32_t)(uint32_t)(acc >> 12);
        }
    }
    *out = r;
}

static uint32_t test_rng = 0x9e3779b9u;

static uint32_t next_random(void) {
    uint32_t x = test_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    test_rng = x;
    return x;
}

static void fill_random(kj_g3_mtx *m) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            m->m[i][j] = (int32_t)next_random();
        }
    }
}

static void assert_mul_matches(const kj_g3_mtx *a, const kj_g3_mtx *b) {
    kj_g3_mtx expect, got;
    mul_reference(&expect, a, b);
    kj_g3_mtx_mul(&got, a, b);
    assert(memcmp(&got, &expect, sizeof(got)) == 0);
}

static void test_mul_random_differential(void) {
    for (int trial = 0; trial < 20000; ++trial) {
        kj_g3_mtx a, b;
        fill_random(&a);
        fill_random(&b);
        if ((trial & 15) == 0) {
            static const int32_t edge[] = {INT32_MIN, INT32_MIN + 1, -1, 0, 1, INT32_MAX};
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    if ((next_random() & 3u) == 0) {
                        a.m[i][j] = edge[next_random() % (sizeof(edge) / sizeof(edge[0]))];
                    }
                    if ((next_random() & 3u) == 0) {
                        b.m[i][j] = edge[next_random() % (sizeof(edge) / sizeof(edge[0]))];
                    }
                }
            }
        }
        assert_mul_matches(&a, &b);
    }
}

static void test_mul_boundaries(void) {
    static const int32_t edge[] = {
        INT32_MIN,  INT32_MIN + 1, -KJ_G3_FX_ONE, -1,        0, 1, KJ_G3_FX_ONE,
        0x40000000, -0x40000000,   INT32_MAX - 1, INT32_MAX,
    };
    const size_t count = sizeof(edge) / sizeof(edge[0]);
    for (size_t x = 0; x < count; ++x) {
        for (size_t y = 0; y < count; ++y) {
            kj_g3_mtx a, b;
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    a.m[i][j] = edge[(x + (size_t)(i * 4 + j)) % count];
                    b.m[i][j] = edge[(y + (size_t)(i * 5 + j * 2)) % count];
                }
            }
            assert_mul_matches(&a, &b);
        }
    }
}

static void test_mul_projective(void) {
    for (int trial = 0; trial < 1000; ++trial) {
        kj_g3_mtx a, b;
        fill_random(&a);
        fill_random(&b);
        b.m[3][0] = 0;
        b.m[3][1] = 0;
        b.m[3][2] = (trial & 1) ? -KJ_G3_FX_ONE : KJ_G3_FX_ONE;
        b.m[3][3] = (int32_t)next_random();
        assert_mul_matches(&a, &b);
    }
}

static void test_mul_aliases(void) {
    for (int trial = 0; trial < 1000; ++trial) {
        kj_g3_mtx a, b, expect, got;
        fill_random(&a);
        fill_random(&b);
        mul_reference(&expect, &a, &b);

        got = a;
        kj_g3_mtx_mul(&got, &got, &b);
        assert(memcmp(&got, &expect, sizeof(got)) == 0);

        got = b;
        kj_g3_mtx_mul(&got, &a, &got);
        assert(memcmp(&got, &expect, sizeof(got)) == 0);

        mul_reference(&expect, &a, &a);
        got = a;
        kj_g3_mtx_mul(&got, &got, &got);
        assert(memcmp(&got, &expect, sizeof(got)) == 0);
    }
}

int main(void) {
    test_identity_and_multiply();
    test_affine_matches_full();
    test_identity_rotation();
    test_sign_and_vector();
    test_mul_random_differential();
    test_mul_boundaries();
    test_mul_projective();
    test_mul_aliases();
    puts("kj_g3_matrix_test: ok");
    return 0;
}
