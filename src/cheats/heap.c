/*
 * heap.c: a first-fit heap with its free blocks listed by address.
 *
 * Free neighbours are always merged, so two blocks in the list never touch.
 */

#include "cheats/heap.h"

#include <string.h>

typedef struct {
    uint32_t size;
    uint32_t next;
} free_block;

/* Every block is a multiple of this, which keeps any type aligned: 8 bytes on
 * the 3DS, 16 on a 64-bit computer. */
#define GRAIN ((uint32_t) _Alignof(max_align_t))

_Static_assert(sizeof(free_block) <= _Alignof(max_align_t), "a free block fits the smallest one");

static free_block *block_at(const kj_heap *heap, uint32_t offset) {
    return (free_block *)(void *)(heap->base + offset);
}

static uint32_t round_up(uint32_t size) {
    return (size + GRAIN - 1) & ~(GRAIN - 1);
}

void kj_heap_init(kj_heap *heap, void *base, uint32_t size) {
    heap->base = base;
    heap->size = size & ~(GRAIN - 1);
    heap->first_free = KJ_HEAP_NONE;
    heap->used = 0;
    heap->peak = 0;
    if (heap->size != 0) {
        heap->first_free = 0;
        *block_at(heap, 0) = (free_block){.size = heap->size, .next = KJ_HEAP_NONE};
    }
}

static void *take(kj_heap *heap, uint32_t size) {
    uint32_t *link = &heap->first_free;

    while (*link != KJ_HEAP_NONE) {
        const uint32_t offset = *link;
        free_block *block = block_at(heap, offset);
        if (block->size >= size) {
            const free_block found = *block;
            if (found.size == size) {
                *link = found.next;
            } else {
                *link = offset + size;
                *block_at(heap, offset + size) =
                    (free_block){.size = found.size - size, .next = found.next};
            }
            heap->used += size;
            if (heap->used > heap->peak) {
                heap->peak = heap->used;
            }
            return heap->base + offset;
        }
        link = &block->next;
    }
    return NULL;
}

static void give(kj_heap *heap, uint32_t offset, uint32_t size) {
    uint32_t before = KJ_HEAP_NONE;
    uint32_t after = heap->first_free;

    while (after != KJ_HEAP_NONE && after < offset) {
        before = after;
        after = block_at(heap, after)->next;
    }
    heap->used -= size;

    free_block *block = block_at(heap, offset);
    *block = (free_block){.size = size, .next = after};
    if (after != KJ_HEAP_NONE && offset + size == after) {
        const free_block merged = *block_at(heap, after);
        block->size += merged.size;
        block->next = merged.next;
    }
    if (before == KJ_HEAP_NONE) {
        heap->first_free = offset;
        return;
    }
    free_block *previous = block_at(heap, before);
    if (before + previous->size == offset) {
        previous->size += block->size;
        previous->next = block->next;
    } else {
        previous->next = offset;
    }
}

void *kj_heap_resize(kj_heap *heap, void *block, size_t old_size, size_t new_size) {
    if (new_size > heap->size) {
        return NULL;
    }
    const uint32_t want = round_up((uint32_t)new_size);
    if (block == NULL) {
        return want == 0 ? NULL : take(heap, want);
    }

    const uint32_t have = round_up((uint32_t)old_size);
    const uint32_t offset = (uint32_t)((uint8_t *)block - heap->base);
    if (want <= have) {
        if (want < have) {
            give(heap, offset + want, have - want);
        }
        return want == 0 ? NULL : block;
    }
    void *moved = take(heap, want);
    if (moved != NULL) {
        memcpy(moved, block, old_size);
        give(heap, offset, have);
    }
    return moved;
}
