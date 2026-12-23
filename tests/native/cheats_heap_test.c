/* Random allocations against a model: no overlap, no leak, nothing lost. */
#include "cheats/heap.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCKS 200
#define HEAP_SIZE 16384

static _Alignas(max_align_t) uint8_t s_memory[HEAP_SIZE + 8];

typedef struct {
    uint8_t *data;
    size_t size;
    uint8_t fill;
} block;

static void check_fill(const block *b, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        assert(b->data[i] == b->fill);
    }
}

int main(void) {
    block blocks[BLOCKS] = {0};
    kj_heap heap;
    unsigned refused = 0;

    memset(s_memory + HEAP_SIZE, 0xA5, 8);
    kj_heap_init(&heap, s_memory, HEAP_SIZE + 5); /* rounds down */
    assert(heap.size == HEAP_SIZE);
    srand(7);
    for (int step = 0; step < 200000; ++step) {
        block *b = &blocks[rand() % BLOCKS];
        const size_t size = rand() % 4 == 0 ? 0 : (size_t)(rand() % 300);
        uint8_t *moved = kj_heap_resize(&heap, b->data, b->size, size);
        if (size != 0 && moved == NULL) {
            assert(b->data == NULL || size > b->size); /* shrinking never fails */
            ++refused;
            check_fill(b, b->size);
            continue;
        }
        const size_t kept = size < b->size ? size : b->size;
        b->data = moved;
        check_fill(b, kept);
        b->size = size;
        b->fill = (uint8_t)step;
        if (size != 0) {
            assert(moved >= s_memory && moved + size <= s_memory + HEAP_SIZE);
            assert((uintptr_t)moved % _Alignof(max_align_t) == 0);
            memset(moved, b->fill, size);
        }
    }
    assert(refused > 100);

    for (int i = 0; i < BLOCKS; ++i) {
        kj_heap_resize(&heap, blocks[i].data, blocks[i].size, 0);
    }
    assert(heap.used == 0);
    /* Everything merged back into one block. */
    assert(kj_heap_resize(&heap, NULL, 0, HEAP_SIZE) == s_memory);
    assert(kj_heap_resize(&heap, NULL, 0, 1) == NULL);
    assert(kj_heap_resize(&heap, NULL, 0, SIZE_MAX) == NULL);
    for (int i = 0; i < 8; ++i) {
        assert(s_memory[HEAP_SIZE + i] == 0xA5);
    }

    kj_heap_init(&heap, s_memory, 0);
    assert(kj_heap_resize(&heap, NULL, 0, 8) == NULL);
    puts("cheats heap: all tests passed");
    return 0;
}
