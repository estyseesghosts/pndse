/*
 * g3d_union_test.c: differential check of the union-palette lookup against
 * the old value-only memcmp reference. Generated bit patterns cover +0/-0,
 * NaN payloads, first-word-only and later-word differences, gids, ordering,
 * and full capacity.
 */
#include "graphics/g3d/g3d_union_internal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *what) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

static kj_g3_matrix matrix_with(uint32_t first, uint32_t rest) {
    kj_g3_matrix m;
    uint32_t words[16];
    words[0] = first;
    for (unsigned i = 1; i < 16; ++i) {
        words[i] = rest;
    }
    memcpy(&m, words, sizeof(m));
    return m;
}

static kj_g3_matrix matrix_words(const uint32_t words[16]) {
    kj_g3_matrix m;
    memcpy(&m, words, sizeof(m));
    return m;
}

/* The original value-only union, kept as the differential reference. */
static int old_union_find_or_add(kj_g3_matrix *u, uint16_t *u_gid, unsigned *count,
                                 unsigned cap, const kj_g3_matrix *m, uint16_t gid,
                                 uint32_t *memcmps) {
    for (unsigned i = 0; i < *count; ++i) {
        ++*memcmps;
        if (gid != 0xFFFFu && u_gid[i] == gid) {
            return (int)i;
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

static uint32_t next_random(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void check_pair_equivalence(const kj_g3_matrix *pool, unsigned pool_count) {
    for (unsigned i = 0; i < pool_count; ++i) {
        for (unsigned j = 0; j < pool_count; ++j) {
            const bool equal = memcmp(&pool[i], &pool[j], sizeof(pool[i])) == 0;
            const bool first_equal =
                kj_g3_matrix_first_word(&pool[i]) == kj_g3_matrix_first_word(&pool[j]);
            const bool filtered = first_equal && memcmp(&pool[i], &pool[j], sizeof(pool[i])) == 0;
            check(equal == filtered, "first-word prefilter must preserve memcmp equality");
            if (!first_equal) {
                check(!equal, "different first words must be unequal");
            }
        }
    }
}

static uint32_t predicted_memcmps(const kj_g3_matrix *u, const uint16_t *u_gid, unsigned count,
                                  const kj_g3_matrix *m, uint16_t gid, int slot,
                                  bool appended) {
    const unsigned visited = slot >= 0 && !appended ? (unsigned)slot + 1u : count;
    const uint32_t first = kj_g3_matrix_first_word(m);
    uint32_t compares = 0;
    for (unsigned i = 0; i < visited; ++i) {
        if (gid != 0xFFFFu && u_gid[i] == gid) {
            break;
        }
        if (kj_g3_matrix_first_word(&u[i]) == first) {
            ++compares;
        }
    }
    return compares;
}

static void check_sequence(const kj_g3_matrix *inputs, const uint16_t *gids, unsigned ops,
                           unsigned cap) {
    kj_g3_matrix old_u[16];
    kj_g3_matrix new_u[16];
    uint16_t old_gid[16];
    uint16_t new_gid[16];
    unsigned old_count = 0;
    unsigned new_count = 0;
    uint32_t old_memcmps = 0;
    uint32_t new_memcmps = 0;

    for (unsigned step = 0; step < ops; ++step) {
        const unsigned before_old = old_count;
        const unsigned before_new = new_count;
        const uint32_t before_memcmps = new_memcmps;
        const int old_slot =
            old_union_find_or_add(old_u, old_gid, &old_count, cap, &inputs[step], gids[step],
                                  &old_memcmps);
        const int new_slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, cap,
                                                     &inputs[step], gids[step], &new_memcmps);
        check(old_slot == new_slot, "slot result differs from reference");
        check(old_count == new_count, "count differs from reference");
        if (old_slot >= 0) {
            check((unsigned)old_slot < new_count, "slot must be in range");
        }
        const bool appended = new_count != before_new;
        check((old_count != before_old) == appended, "append flag differs");
        check(new_memcmps - before_memcmps ==
                  predicted_memcmps(new_u, new_gid, before_new, &inputs[step], gids[step], new_slot,
                                    appended),
              "memcmp counter must count only full comparisons");
        for (unsigned i = 0; i < new_count; ++i) {
            check(memcmp(&old_u[i], &new_u[i], sizeof(new_u[i])) == 0,
                  "union matrix bytes differ");
            check(old_gid[i] == new_gid[i], "union gid differs");
        }
    }
}

static void check_capacity_and_order(void) {
    kj_g3_matrix old_u[16];
    kj_g3_matrix new_u[16];
    uint16_t old_gid[16];
    uint16_t new_gid[16];
    unsigned old_count = 0;
    unsigned new_count = 0;
    uint32_t old_memcmps = 0;
    uint32_t new_memcmps = 0;

    const kj_g3_matrix zero = matrix_with(0x00000000u, 0);
    const kj_g3_matrix neg_zero = matrix_with(0x80000000u, 0);
    const kj_g3_matrix nan_a = matrix_with(0x7fc00000u, 0x11111111u);
    const kj_g3_matrix nan_b = matrix_with(0x7fc00000u, 0x11111112u);
    const kj_g3_matrix nan_same = matrix_with(0x7fc00000u, 0x11111111u);
    const uint32_t words[16] = {0x3f800000u, 0x40000000u, 0x40400000u, 0x40800000u,
                                0x40a00000u, 0x40c00000u, 0x40e00000u, 0x41000000u,
                                0x41100000u, 0x41200000u, 0x41300000u, 0x41400000u,
                                0x41500000u, 0x41600000u, 0x41700000u, 0x41800000u};
    const kj_g3_matrix full_a = matrix_words(words);
    uint32_t words_b[16];
    memcpy(words_b, words, sizeof(words_b));
    words_b[15] ^= 1u;
    const kj_g3_matrix full_b = matrix_words(words_b);

    /* cap = 0 is immediately full and never appends. */
    int slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 0, &zero, 0x20, &new_memcmps);
    check(slot == -1 && new_count == 0 && new_memcmps == 0, "cap 0 must return full");

    /* Fill cap 3 in order; duplicates match the first slot, full rejects a miss. */
    const kj_g3_matrix seq[] = {zero, neg_zero, nan_a, nan_b, nan_same, full_a, full_b};
    const uint16_t seq_gids[] = {0x10, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    for (unsigned i = 0; i < 6; ++i) {
        const int old_slot = old_union_find_or_add(old_u, old_gid, &old_count, 3, &seq[i],
                                                   seq_gids[i], &old_memcmps);
        const int new_slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 3, &seq[i],
                                                     seq_gids[i], &new_memcmps);
        check(old_slot == new_slot && old_count == new_count, "capacity boundary differs");
    }
    check(old_count == 3 && new_count == 3, "capacity 3 must fill exactly");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 3, &zero, 0xFFFF, &new_memcmps);
    check(slot == 0 && new_count == 3, "+0 duplicate must match while full");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 3, &neg_zero, 0xFFFF,
                                   &new_memcmps);
    check(slot == 1 && new_count == 3, "-0 duplicate must stay distinct from +0");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 3, &full_a, 0xFFFF, &new_memcmps);
    check(slot == -1 && new_count == 3, "miss at capacity must stay full");
    check(old_u[0].m[0][0] == 0.0f && new_u[0].m[0][0] == 0.0f, "zero bits preserved");

    /* Same gid returns that slot even when bytes differ, as before. */
    old_count = 0;
    new_count = 0;
    old_memcmps = 0;
    new_memcmps = 0;
    old_union_find_or_add(old_u, old_gid, &old_count, 16, &nan_a, 0x42, &old_memcmps);
    kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &nan_a, 0x42, &new_memcmps);
    const int old_by_gid = old_union_find_or_add(old_u, old_gid, &old_count, 16, &nan_b, 0x42,
                                                 &old_memcmps);
    const int new_by_gid = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &nan_b, 0x42,
                                                   &new_memcmps);
    check(old_by_gid == 0 && new_by_gid == 0 && old_count == 1 && new_count == 1,
          "gid match must take precedence over bytes");
    check(new_memcmps == 0, "gid match must not count a memcmp");

    /* gid 0xFFFF skips gid and compares bytes; NaN payload and later-word bits matter. */
    new_count = 0;
    new_memcmps = 0;
    kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &nan_a, 0xFFFF, &new_memcmps);
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &nan_same, 0xFFFF,
                                   &new_memcmps);
    check(slot == 0 && new_count == 1, "identical NaN bits must match");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &nan_b, 0xFFFF, &new_memcmps);
    check(slot == 1 && new_count == 2, "NaN payload difference must append");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &full_a, 0xFFFF,
                                   &new_memcmps);
    check(slot == 2 && new_count == 3, "first full matrix must append");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &full_b, 0xFFFF,
                                   &new_memcmps);
    check(slot == 3 && new_count == 4, "last-word difference must append");
    slot = kj_g3_union_find_or_add(new_u, new_gid, &new_count, 16, &full_a, 0xFFFF,
                                   &new_memcmps);
    check(slot == 2 && new_count == 4, "first-word match plus later words must match");
}

int main(void) {
    const uint32_t corner_words[][16] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x80000000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x7fc00000u, 0x11111111u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x7fc00000u, 0x11111112u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x7f800000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0xff800000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x00000001u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x3f800000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x3f800000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1},
        {0x3f800000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x7fc00000u, 0x11111111u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
         0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
         0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
        {0xffffffffu, 0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
         0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
         0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
        {0x00000000u, 0x80000000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {0x00000000u, 0x00000000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    };
    kj_g3_matrix pool[128];
    const unsigned corner_count = (unsigned)(sizeof(corner_words) / sizeof(corner_words[0]));
    for (unsigned i = 0; i < corner_count; ++i) {
        pool[i] = matrix_words(corner_words[i]);
    }
    uint32_t rng = 0x9e3779b9u;
    unsigned pool_count = corner_count;
    for (unsigned i = 0; i < 96; ++i) {
        uint32_t words[16];
        for (unsigned k = 0; k < 16; ++k) {
            words[k] = next_random(&rng);
        }
        if ((i % 3) == 0) {
            memcpy(words, corner_words[i % corner_count], sizeof(words));
            if ((i % 6) == 0) {
                words[15] ^= next_random(&rng);
            } else {
                words[(i % 15) + 1] ^= next_random(&rng);
            }
        }
        pool[pool_count++] = matrix_words(words);
    }
    check_pair_equivalence(pool, pool_count);
    check_capacity_and_order();

    for (unsigned round = 0; round < 24; ++round) {
        const unsigned caps[] = {0, 1, 2, 3, 6, 16};
        const unsigned cap = caps[round % 6u];
        const unsigned ops = 200u + round * 37u;
        kj_g3_matrix inputs[1200];
        uint16_t gids[1200];
        uint32_t local_rng = 0x12345678u + round * 7919u;
        uint16_t live_gid[16];
        unsigned live_count = 0;
        for (unsigned i = 0; i < ops; ++i) {
            const unsigned pick = next_random(&local_rng) % pool_count;
            inputs[i] = pool[pick];
            uint32_t gid_word = next_random(&local_rng);
            if ((gid_word & 3u) == 0 && live_count != 0) {
                gids[i] = live_gid[gid_word % live_count];
            } else if ((gid_word & 7u) == 0) {
                gids[i] = 0xFFFFu;
            } else {
                gids[i] = (uint16_t)(gid_word & 0xFFu);
            }
            if (live_count < 16 && (gid_word & 1u) != 0) {
                live_gid[live_count++] = gids[i];
            }
        }
        check_sequence(inputs, gids, ops, cap);
    }

    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("g3d_union_test: ok\n");
    return 0;
}
