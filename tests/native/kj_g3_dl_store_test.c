/*
 * kj_g3_dl_store_test.c: storage-only tests for the retained display-list
 * owner. The real kj_g3_dl_store.c is compiled, but the bump arena is replaced
 * by a small deterministic stub so full-arena and flush behaviour can be
 * driven without a 6 MiB host allocation.
 *
 * This test does not exercise replay, vertex planning or live DS state; those
 * remain covered by the cached/uncached differential fixtures.
 */

#include "kj_g3_arena.h"
#include "kj_g3_dl_internal.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_ARENA_BYTES 512u

static uint8_t s_arena[TEST_ARENA_BYTES];
static uint32_t s_used;
static unsigned s_resets, s_releases;
static bool s_alloc_fail;

void *kj_g3_arena_alloc(uint32_t bytes) {
    if (s_alloc_fail || bytes == 0u || bytes > UINT32_MAX - 3u) {
        return NULL;
    }
    const uint32_t aligned = (bytes + 3u) & ~3u;
    if (aligned > TEST_ARENA_BYTES - s_used) {
        return NULL;
    }
    void *p = s_arena + s_used;
    s_used += aligned;
    return p;
}

void kj_g3_arena_reset(void) {
    s_used = 0;
    ++s_resets;
}

uint32_t kj_g3_arena_used(void) {
    return s_used;
}

void kj_g3_arena_release(void) {
    s_used = 0;
    ++s_releases;
}

/* Pointers 1024 uint32_t apart hash into the same 8-probe bucket: the hash
 * multiplies (ptr >> 2) by an odd constant, so the low ten bits depend only
 * on (ptr >> 2) mod 1024. */
static uint32_t s_probe[9u * 1024u];
static uint32_t s_words[16];

static void seed(dl_entry *e, const uint32_t *ptr, uint32_t count, uint32_t frame) {
    assert(e != NULL && e->ptr == NULL);
    e->ptr = ptr;
    e->count = count;
    e->last_frame = frame;
}

static void test_empty_hit_and_count(void) {
    kj_g3_dl_store_reset();
    dl_entry *a = kj_g3_dl_store_lookup(s_words, 16u);
    assert(a != NULL && a->ptr == NULL);
    seed(a, s_words, 16u, 5u);
    assert(kj_g3_dl_store_lookup(s_words, 16u) == a);

    /* Same pointer, different word count: a different key must not hit the
     * live entry. With one occupied slot the probe finds an empty one first. */
    dl_entry *b = kj_g3_dl_store_lookup(s_words, 20u);
    assert(b != NULL && b != a && b->ptr == NULL);
    seed(b, s_words, 20u, 6u);
    assert(kj_g3_dl_store_lookup(s_words, 16u) == a);
    assert(kj_g3_dl_store_lookup(s_words, 20u) == b);
    puts("PASS store: empty slots, identity+count hits, same pointer/different count");
}

static void test_collision_lru(void) {
    kj_g3_dl_store_reset();
    const uint32_t *p[8];
    for (unsigned i = 0; i < 8; ++i) {
        p[i] = s_probe + i * 1024u;
        seed(kj_g3_dl_store_lookup(p[i], 16u), p[i], 16u, i + 1u);
    }
    /* All eight probes are occupied. The least recently used frame wins. */
    const uint32_t *extra = s_probe + 8u * 1024u;
    dl_entry *victim = kj_g3_dl_store_lookup(extra, 16u);
    assert(victim != NULL && victim->ptr == p[0] && victim->last_frame == 1u);

    /* After refreshing that entry, the next victim is frame 2. */
    victim->last_frame = 100u;
    victim = kj_g3_dl_store_lookup(extra, 16u);
    assert(victim != NULL && victim->ptr == p[1] && victim->last_frame == 2u);

    /* Equal frames keep the deterministic first-probe tie-break. */
    kj_g3_dl_store_reset();
    for (unsigned i = 0; i < 8; ++i) {
        seed(kj_g3_dl_store_lookup(p[i], 16u), p[i], 16u, 7u);
    }
    victim = kj_g3_dl_store_lookup(extra, 16u);
    assert(victim != NULL && victim->ptr == p[0]);
    puts("PASS store: eight-probe collisions, LRU victim and first-probe tie-break");
}

static void test_storage_reuse_and_reset(void) {
    kj_g3_dl_store_reset();
    dl_entry *e = kj_g3_dl_store_lookup(s_words, 16u);
    seed(e, s_words, 16u, 3u);
    e->words = s_words;
    e->recorded = true;
    e->never = true;
    e->cap_events = 42u;
    /* Re-recordings reuse the same slot and its retained capacities. */
    assert(kj_g3_dl_store_lookup(s_words, 16u) == e);
    assert(e->recorded && e->cap_events == 42u && e->words == s_words);

    /* A wholesale flush must clear every entry: no live entry may keep
     * pointing into arena storage that the reset just reclaimed. */
    kj_g3_dl_store_reset();
    dl_entry *f = kj_g3_dl_store_lookup(s_words, 16u);
    assert(f != NULL && f->ptr == NULL && !f->recorded && !f->never);
    assert(f->words == NULL && f->cap_events == 0u && f->last_frame == 0u);
    puts("PASS store: storage reuse across re-recordings; flush clears stale references");
}

static void test_arena_full_flush_and_rerecord(void) {
    const unsigned resets = s_resets;
    kj_g3_dl_store_reset();
    assert(s_resets == resets + 1u);
    assert(kj_g3_dl_store_used() == 0u);

    void *blocks[TEST_ARENA_BYTES / 16u];
    size_t n = 0;
    while (kj_g3_dl_store_alloc(16u) != NULL) {
        assert(n < sizeof(blocks) / sizeof(blocks[0]));
        blocks[n++] = (void *)1;
    }
    assert(n == TEST_ARENA_BYTES / 16u);
    assert(kj_g3_dl_store_used() == TEST_ARENA_BYTES);
    assert(kj_g3_dl_store_alloc(4u) == NULL); /* full arena rejects */

    /* After the flush, recording can allocate again. */
    kj_g3_dl_store_reset();
    assert(kj_g3_dl_store_used() == 0u);
    assert(kj_g3_dl_store_alloc(16u) != NULL);
    assert(kj_g3_dl_store_used() == 16u);
    puts("PASS store: full arena, wholesale flush, subsequent re-recording");
}

static void test_reserve_bounds(void) {
    kj_g3_dl_store_reset();
    void *p = NULL;
    uint32_t cap = 0;
    assert(kj_g3_dl_store_reserve(&p, &cap, 4u, 4u));
    assert(cap == 4u && p != NULL);
    const void *first = p;
    assert(kj_g3_dl_store_reserve(&p, &cap, 4u, 4u)); /* existing storage reused */
    assert(cap == 4u && p == first);

    const uint32_t used = kj_g3_dl_store_used();
    assert(!kj_g3_dl_store_reserve(&p, &cap, UINT32_MAX, 4u));
    assert(!kj_g3_dl_store_reserve(&p, &cap, 8u, 0u));
    assert(!kj_g3_dl_store_reserve(&p, &cap, UINT32_MAX / 2u + 1u, 4u));
    assert(cap == 4u && p == first && kj_g3_dl_store_used() == used);

    s_alloc_fail = true;
    assert(!kj_g3_dl_store_reserve(&p, &cap, 8u, 4u));
    assert(cap == 4u && p == first && kj_g3_dl_store_used() == used);
    s_alloc_fail = false;
    assert(kj_g3_dl_store_reserve(&p, &cap, 8u, 4u)); /* recoverable */
    assert(cap == 8u && kj_g3_dl_store_used() == used + 32u);
    puts("PASS store: bounded reserve, no state change on failure, recoverable");
}

static void test_flush_accounting_and_shutdown(void) {
    kj_g3_dl_store_reset_flushes(); /* drain earlier test resets */
    kj_g3_dl_store_reset();
    kj_g3_dl_store_reset();
    assert(kj_g3_dl_store_flushes() == 2u); /* capture does not reset */
    assert(kj_g3_dl_store_flushes() == 2u);
    kj_g3_dl_store_reset_flushes();
    assert(kj_g3_dl_store_flushes() == 0u);

    const unsigned releases = s_releases;
    kj_g3_dl_store_shutdown();
    assert(s_releases == releases + 1u && kj_g3_dl_store_used() == 0u);
    assert(kj_g3_dl_store_lookup(s_words, 16u)->ptr == NULL);
    puts("PASS store: flush accounting and shutdown clear owned storage");
}

int main(void) {
    test_empty_hit_and_count();
    test_collision_lru();
    test_storage_reuse_and_reset();
    test_arena_full_flush_and_rerecord();
    test_reserve_bounds();
    test_flush_accounting_and_shutdown();
    puts("PASS kj_g3_dl_store: all cases");
    return 0;
}
