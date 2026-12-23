/* Fault-injection test for the arena's lazy backing allocation.
 *
 * kj_g3_arena.c is compiled with KJ_G3_ARENA_MALLOC/FREE pointed at the
 * counters below. Invalid or impossible requests must not acquire the 6 MiB
 * store, and a failed allocation must leave the bump state untouched.
 * Build through tests/native/run_host.py.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "kj_g3_arena.h"

static unsigned s_malloc_calls;
static unsigned s_fail_next;

void *kj_g3_arena_test_malloc(size_t bytes) {
    ++s_malloc_calls;
    if (s_fail_next != 0u) {
        s_fail_next = 0u;
        return NULL;
    }
    return malloc(bytes);
}

void kj_g3_arena_test_free(void *ptr) {
    free(ptr);
}

int main(void) {
    assert(kj_g3_arena_alloc(0) == NULL);
    assert(kj_g3_arena_alloc(UINT32_MAX) == NULL);
    assert(kj_g3_arena_alloc(UINT32_MAX - 3u) == NULL);
    assert(kj_g3_arena_alloc(UINT32_MAX - 2u) == NULL);
    assert(s_malloc_calls == 0u); /* no backing store for invalid requests */
    assert(kj_g3_arena_used() == 0u);

    s_fail_next = 1u;
    assert(kj_g3_arena_alloc(4) == NULL);
    assert(s_malloc_calls == 1u);
    assert(kj_g3_arena_used() == 0u);
    assert(kj_g3_arena_alloc(4) != NULL); /* retry allocates lazily */
    assert(s_malloc_calls == 2u);
    assert(kj_g3_arena_used() == 4u);

    kj_g3_arena_reset();
    assert(kj_g3_arena_used() == 0u);
    assert(kj_g3_arena_alloc(1) != NULL); /* reuse, no new backing store */
    assert(s_malloc_calls == 2u);

    kj_g3_arena_release();
    assert(kj_g3_arena_used() == 0u);
    assert(kj_g3_arena_alloc(4) != NULL);
    assert(s_malloc_calls == 3u);
    kj_g3_arena_release();

    puts("PASS kj_g3_arena: invalid requests do not allocate; failures are recoverable");
    return 0;
}
