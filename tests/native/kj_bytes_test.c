/*
 * kj_bytes_test.c: kj_bytes_same against memcmp for every short length,
 * every alignment pair and every mismatch position, plus the long ranges
 * the caches compare. On the host this covers the inline version; built for
 * ARM it covers the burst loads.
 */
#include "runtime/kj_bytes.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define SHORT_MAX 100u
#define GUARD 8u

static _Alignas(32) uint8_t s_a[0x4000 + 2 * GUARD];
static _Alignas(32) uint8_t s_b[0x4000 + 2 * GUARD];

static void check(const uint8_t *a, const uint8_t *b, size_t size_bytes) {
    if (kj_bytes_same(a, b, size_bytes) != (memcmp(a, b, size_bytes) == 0)) {
        fprintf(stderr, "FAIL size %u, offsets %u %u\n", (unsigned)size_bytes,
                (unsigned)((uintptr_t)a & 3u), (unsigned)((uintptr_t)b & 3u));
        exit(EXIT_FAILURE);
    }
}

static void check_range(size_t a_offset, size_t b_offset, size_t size_bytes) {
    uint8_t *a = s_a + a_offset;
    uint8_t *b = s_b + b_offset;
    for (size_t i = 0; i < size_bytes; ++i) {
        a[i] = b[i] = (uint8_t)(i * 37u + 11u);
    }
    /* Different bytes just outside the range must not matter. */
    a[size_bytes] = 1;
    b[size_bytes] = 2;
    check(a, b, size_bytes);
    const size_t step = size_bytes > SHORT_MAX ? 61u : 1u;
    for (size_t i = 0; i < size_bytes; i += step) {
        b[i] ^= 0x80u;
        check(a, b, size_bytes);
        b[i] ^= 0x80u;
    }
}

int main(void) {
    for (size_t a_offset = 0; a_offset < 4; ++a_offset) {
        for (size_t b_offset = 0; b_offset < 4; ++b_offset) {
            for (size_t size_bytes = 0; size_bytes <= SHORT_MAX; ++size_bytes) {
                check_range(a_offset, b_offset, size_bytes);
            }
        }
    }
    static const size_t LONG[] = {512, 0x400, 0x800, 0x2000, 0x3FFC, 0x4000};
    for (size_t i = 0; i < sizeof(LONG) / sizeof(LONG[0]); ++i) {
        check_range(0, 4, LONG[i]);
    }
    puts("PASS kj_bytes: same answer as memcmp");
    return EXIT_SUCCESS;
}
