/*
 * kj_bytes.c: the ARM11 side of kj_bytes_same. newlib's memcmp spends 11
 * instructions on each word; in the Goldenrod field benchmark
 * (tests/inputs/release-bench-goldenrod.txt) that was 28% of the
 * instructions of a picture. Burst loads compare the same bytes in the same
 * order with about 2 per word. No preload: its benefit on this core is
 * unmeasured (coffeepot ctr/engineering/cpu-optimization.md).
 */
#include "kj_bytes.h"

#if defined(__arm__) && !defined(__thumb__)

#include <stdint.h>

#define BLOCK_BYTES 32u

bool kj_bytes_same(const void *a, const void *b, size_t size_bytes) {
    /* LDM faults on an unaligned address. */
    if ((((uintptr_t)a | (uintptr_t)b) & 3u) != 0) {
        return memcmp(a, b, size_bytes) == 0;
    }
    size_t blocks = size_bytes / BLOCK_BYTES;
    if (blocks != 0) {
        /* Leaves with `blocks` 0 when every block matched, else nonzero. */
        __asm__("1:\n\t"
                "ldmia %[a]!, {r3-r6}\n\t"
                "ldmia %[b]!, {r7-r10}\n\t"
                "cmp r3, r7\n\t"
                "cmpeq r4, r8\n\t"
                "cmpeq r5, r9\n\t"
                "cmpeq r6, r10\n\t"
                "bne 2f\n\t"
                "ldmia %[a]!, {r3-r6}\n\t"
                "ldmia %[b]!, {r7-r10}\n\t"
                "cmp r3, r7\n\t"
                "cmpeq r4, r8\n\t"
                "cmpeq r5, r9\n\t"
                "cmpeq r6, r10\n\t"
                "bne 2f\n\t"
                "subs %[blocks], %[blocks], #1\n\t"
                "bne 1b\n"
                "2:"
                : [a] "+r"(a), [b] "+r"(b), [blocks] "+r"(blocks)
                :
                : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
        if (blocks != 0) {
            return false;
        }
    }
    const size_t tail_bytes = size_bytes % BLOCK_BYTES;
    return tail_bytes == 0 || memcmp(a, b, tail_bytes) == 0;
}

#endif
