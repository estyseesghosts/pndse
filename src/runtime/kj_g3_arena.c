/*
 * kj_g3_arena.c: the retained display-list bump arena.
 *
 * One 6 MiB allocation replaces thousands of small per-list allocations. The
 * arena is reset as a unit when the cache is flushed and released at
 * shutdown; individual retained lists never own or free parts of it.
 */

#include "kj_g3_arena.h"

#include <stddef.h>
#include <stdlib.h>

#define KJ_G3_ARENA_BYTES (6u * 1024u * 1024u)

/* Processor-only hooks for the fault-injection fixture. With no defines the
 * tokens are exactly malloc/free, so production code is unchanged. */
#ifndef KJ_G3_ARENA_MALLOC
#define KJ_G3_ARENA_MALLOC malloc
#endif
#ifndef KJ_G3_ARENA_FREE
#define KJ_G3_ARENA_FREE free
#endif

static uint8_t *s_arena;
static uint32_t s_used;

void *kj_g3_arena_alloc(uint32_t bytes) {
    /* Reject impossible requests before lazily allocating the 6 MiB backing
     * store: an invalid request must not acquire a resource. */
    if (bytes == 0 || bytes > UINT32_MAX - 3u) {
        return NULL;
    }
    const uint32_t aligned = (bytes + 3u) & ~3u;
    /* s_used <= KJ_G3_ARENA_BYTES is the arena's invariant. */
    if (s_used > KJ_G3_ARENA_BYTES || aligned > KJ_G3_ARENA_BYTES - s_used) {
        return NULL;
    }
    if (s_arena == NULL) {
        s_arena = KJ_G3_ARENA_MALLOC(KJ_G3_ARENA_BYTES);
        if (s_arena == NULL) {
            return NULL;
        }
    }
    void *ptr = s_arena + s_used;
    s_used += aligned;
    return ptr;
}

void kj_g3_arena_reset(void) {
    s_used = 0;
}

uint32_t kj_g3_arena_used(void) {
    return s_used;
}

void kj_g3_arena_release(void) {
    KJ_G3_ARENA_FREE(s_arena);
    s_arena = NULL;
    s_used = 0;
}
