#ifndef KJ_BYTES_H
#define KJ_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/*
 * True when the first `size_bytes` of `a` and `b` are equal. The caches use
 * it to prove a retained copy still matches its source, which is almost
 * always true, so the whole range is normally read. Neither range is
 * modified; any alignment is accepted, word alignment is the fast case.
 */
#if defined(__arm__) && !defined(__thumb__)
bool kj_bytes_same(const void *a, const void *b, size_t size_bytes);
#else
static inline bool kj_bytes_same(const void *a, const void *b, size_t size_bytes) {
    return memcmp(a, b, size_bytes) == 0;
}
#endif

#endif
