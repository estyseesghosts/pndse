/*
 * g3d_union_internal.h: union-palette lookup shared by g3d.c and host tests.
 * Never include outside src/graphics/g3d and tests/native.
 */
#ifndef KJ_GRAPHICS_G3D_G3D_UNION_INTERNAL_H
#define KJ_GRAPHICS_G3D_G3D_UNION_INTERNAL_H

#include "runtime/kj_bridge.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The first 32 bits of a palette matrix as a uint32_t bit pattern. memcpy
 * keeps the representation access defined. Comparing this word rejects
 * unequal matrices before the full memcmp. The contract is bitwise
 * equality, so +0/-0 and NaN payloads stay distinct exactly as memcmp sees
 * them. */
static inline uint32_t kj_g3_matrix_first_word(const kj_g3_matrix *m) {
    uint32_t word;
    memcpy(&word, &m->m[0][0], sizeof(word));
    return word;
}

/* Slot of m in [0, *count) by gid or identical bytes, or -1 if absent and
 * the union is full. A miss with room appends m and gid. When non-NULL,
 * *memcmps counts full-byte comparisons; the first-word check rejects
 * unequal matrices before one. */
static inline int kj_g3_union_find_or_add(kj_g3_matrix *u, uint16_t *u_gid, unsigned *count,
                                          unsigned cap, const kj_g3_matrix *m, uint16_t gid,
                                          uint32_t *memcmps) {
    const uint32_t first = kj_g3_matrix_first_word(m);
    for (unsigned i = 0; i < *count; ++i) {
        if (gid != 0xFFFFu && u_gid[i] == gid) {
            return (int)i;
        }
        if (kj_g3_matrix_first_word(&u[i]) != first) {
            continue;
        }
        if (memcmps != NULL) {
            ++*memcmps;
        }
        if (memcmp(&u[i], m, sizeof(*m)) == 0) {
            return (int)i;
        }
    }
    if (*count >= cap) {
        return -1;
    }
    u[*count] = *m;
    u_gid[*count] = gid;
    ++*count;
    return (int)(*count - 1);
}

#endif
