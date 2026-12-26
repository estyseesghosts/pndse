/*
 * kj_g3_pool_internal.h: opt-in shadow tables for frame matrix pool
 * content repetition.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The
 * observers read the 64-byte matrices being appended to the frame's matrix
 * list; they never alter the filing path or its outputs. Enabled with
 * KJ_G3_POOL_DIAG (KJ_G3_POOL_OBSERVER); disabled by default and always off
 * under HGSS_PROFILE_OFF.
 */
#ifndef KJ_G3_POOL_INTERNAL_H
#define KJ_G3_POOL_INTERNAL_H

#include "kj_g3_internal.h"

#if KJ_G3_POOL_OBSERVER
/* One bucket per possible frame matrix entry (KJ_G3_MAX_MATRICES = 4096),
 * direct-mapped by the low 12 bits of the content hash. Two tables track the
 * previous and current SWAP_BUFFERS window: 2 * 4096 * 8 = 64 KiB of static
 * BSS, present only when the opt-in observer is enabled. Because the table is
 * direct-mapped and compares only the 32-bit hash, bucket evictions and hash
 * collisions can miscount; the counters are an estimate, not exact equality
 * counts. */
#define KJ_G3_POOL_SHADOW_BUCKETS 4096u

typedef struct kj_g3_pool_shadow_entry {
    uint32_t hash; /* 0 means empty; the hash never returns 0 */
    uint32_t slot; /* batch palette slot index returned by the filing path */
} kj_g3_pool_shadow_entry;

static kj_g3_pool_shadow_entry s_pool_shadow_prev[KJ_G3_POOL_SHADOW_BUCKETS];
static kj_g3_pool_shadow_entry s_pool_shadow_cur[KJ_G3_POOL_SHADOW_BUCKETS];

/* FNV-1a over the 64 bytes of kj_g3_matrix (16 float words, IEEE-754 bit
 * patterns): basis 2166136261u, prime 16777619u, h = (h ^ byte) * prime per
 * byte in memory order; 0 is remapped to 1 so 0 can be the empty sentinel.
 * This is a 32-bit fingerprint: palette_slot_matrix compares all 64 bytes
 * with memcmp, and equal hashes do not prove equal matrices. */
static uint32_t kj_g3_pool_content_hash(const kj_g3_matrix *m) {
    const uint8_t *bytes = (const uint8_t *)m;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(*m); ++i) {
        h ^= bytes[i];
        h *= 16777619u;
    }
    return h != 0u ? h : 1u;
}

/* Observer at a frame matrix list append: hashes the content, compares it
 * against the previous SWAP_BUFFERS window's bucket, then records the content
 * and palette slot in the current window's bucket. All pool counters
 * increment here. */
static void kj_g3_pool_shadow_file(const kj_g3_matrix *m, uint32_t slot) {
    const uint32_t hash = kj_g3_pool_content_hash(m);
    const uint32_t bucket = hash & (KJ_G3_POOL_SHADOW_BUCKETS - 1u);
    const kj_g3_pool_shadow_entry *prev = &s_pool_shadow_prev[bucket];
    kj_g3_pool_shadow_entry *cur = &s_pool_shadow_cur[bucket];

    ++s_work.pool_files;
    if (prev->hash == hash) {
        ++s_work.pool_content_repeat;
        if (prev->slot == slot) {
            ++s_work.pool_slot_repeat;
        }
    } else {
        ++s_work.pool_content_new;
    }
    if (cur->hash != hash) {
        cur->hash = hash;
        cur->slot = slot;
        ++s_work.pool_content_distinct;
    }
}

/* Called at SWAP_BUFFERS, which resets the frame matrix pool and list. The
 * current window's observations become the previous window, and a fresh
 * window begins; this is the swap cadence downstream caches collide with,
 * not the slower title-picture cadence. */
static void kj_g3_pool_shadow_rotate(void) {
    memcpy(s_pool_shadow_prev, s_pool_shadow_cur, sizeof(s_pool_shadow_prev));
    memset(s_pool_shadow_cur, 0, sizeof(s_pool_shadow_cur));
}

#endif

#endif
