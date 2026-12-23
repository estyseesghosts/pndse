/*
 * kj_g3_dl_store.c: retained display-list entry storage and replacement.
 *
 * One 1024-entry array and the bump arena it draws from. The live geometry
 * engine borrows entries through lookup() and writes their recording fields
 * itself; this module never reads matrices, lighting, primitive state or the
 * frame builder. Flushing and shutdown are wholesale operations, as required
 * by the bump arena's ownership model.
 */

#include "kj_g3_dl_internal.h"

#include "kj_g3_arena.h"

static dl_entry s_dl[DL_SLOTS];
static uint32_t s_flushes;

void *kj_g3_dl_store_alloc(uint32_t bytes) {
    return kj_g3_arena_alloc(bytes);
}

bool kj_g3_dl_store_reserve(void **ptr, uint32_t *cap, uint32_t need, uint32_t elem) {
    if (need <= *cap) {
        return true;
    }
    if (elem == 0u || need > UINT32_MAX / elem) {
        return false;
    }
    const uint32_t bytes = need * elem;
    if (bytes > UINT32_MAX - 3u) { /* the arena rounds the request up by 3 */
        return false;
    }
    void *p = kj_g3_dl_store_alloc(bytes);
    if (p == NULL) {
        return false;
    }
    *ptr = p;
    *cap = need;
    return true;
}

uint32_t kj_g3_dl_store_used(void) {
    return kj_g3_arena_used();
}

dl_entry *kj_g3_dl_store_lookup(const uint32_t *ptr, uint32_t count) {
    const uint32_t h = (uint32_t)(((uintptr_t)ptr >> 2) * 2654435761u ^ count * 40503u);
    uint32_t i = h & (DL_SLOTS - 1u);
    dl_entry *victim = NULL;
    for (uint32_t n = 0; n < 8; ++n, i = (i + 1u) & (DL_SLOTS - 1u)) {
        dl_entry *e = &s_dl[i];
        if ((e->ptr == ptr && e->count == count) || e->ptr == NULL) {
            return e;
        }
        if (victim == NULL || e->last_frame < victim->last_frame) {
            victim = e;
        }
    }
    return victim;
}

void kj_g3_dl_store_reset(void) {
    memset(s_dl, 0, sizeof(s_dl));
    kj_g3_arena_reset();
#ifndef HGSS_PROFILE_OFF
    ++s_flushes;
#endif
}

void kj_g3_dl_store_shutdown(void) {
    kj_g3_arena_release();
    memset(s_dl, 0, sizeof(s_dl));
}

uint32_t kj_g3_dl_store_flushes(void) {
    return s_flushes;
}

void kj_g3_dl_store_reset_flushes(void) {
    s_flushes = 0;
}
