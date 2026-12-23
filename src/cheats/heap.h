/*
 * heap.h: the fixed block of memory that cheat scripts live in.
 *
 * When it is full the script fails and the game never notices. The caller
 * passes a block's size back when freeing it, which is how Lua works, so
 * blocks carry no header.
 */

#ifndef KJ_CHEATS_HEAP_H
#define KJ_CHEATS_HEAP_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *base; /* borrowed */
    uint32_t size;
    uint32_t first_free; /* offset, or KJ_HEAP_NONE */
    uint32_t used;
    uint32_t peak;
} kj_heap;

#define KJ_HEAP_NONE UINT32_MAX

/* Manages `size` bytes at `base`, which must be aligned as malloc's blocks are
 * and must outlive the heap. The size is rounded down to that alignment. */
void kj_heap_init(kj_heap *heap, void *base, uint32_t size);

/* Resizes `block` from `old_size` to `new_size` bytes and returns it, moved if
 * need be. NULL and any `old_size` allocate; `new_size` 0 frees and returns
 * NULL. Returns NULL and keeps the old block when there is no room. Shrinking
 * never fails. */
void *kj_heap_resize(kj_heap *heap, void *block, size_t old_size, size_t new_size);

#endif
