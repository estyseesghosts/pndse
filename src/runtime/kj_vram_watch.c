/*
 * kj_vram_watch.c: see kj_vram_watch.h.
 *
 * One global write counter and a stamp per 1 KiB unit of each watched
 * region. The regions are separate address ranges backed by separate
 * storage; a write that spans two never happens for one buffer.
 */
#include "kj_vram_watch.h"

#include "nitro_port_gx3d.h"

#include <string.h>

#define WATCH_UNIT_SHIFT 10u
#define WATCH_MAX_BYTES 0xA4000u
#define WATCH_UNITS_MAX (WATCH_MAX_BYTES >> WATCH_UNIT_SHIFT)
#define WATCH_REGIONS 6u
#define WATCH_TOTAL_UNITS (WATCH_REGIONS * WATCH_UNITS_MAX)

typedef struct watch_region {
    uintptr_t base;
    uint32_t size;
    uint32_t first_unit; /* slice into s_stamps */
    uint32_t units;
} watch_region;

static watch_region s_regions[WATCH_REGIONS];
static uint32_t s_region_count;
static uint32_t s_stamps[WATCH_TOTAL_UNITS];
static uint32_t s_units_used;
static uint32_t s_now;

void kj_vram_watch_init(const void *memory, size_t size_bytes) {
    memset(s_regions, 0, sizeof(s_regions));
    memset(s_stamps, 0, sizeof(s_stamps));
    s_region_count = 0;
    s_units_used = 0;
    s_now = 0;
    if (memory != NULL && size_bytes != 0u) {
        kj_vram_watch_add(memory, size_bytes);
    }
}

void kj_vram_watch_add(const void *memory, size_t size_bytes) {
    if (memory == NULL || size_bytes == 0u || size_bytes > WATCH_MAX_BYTES ||
        s_region_count >= WATCH_REGIONS) {
        return;
    }
    for (uint32_t r = 0; r < s_region_count; ++r) {
        if (s_regions[r].base == (uintptr_t)memory) {
            return; /* already watched */
        }
    }
    const uint32_t units =
        ((uint32_t)size_bytes + (1u << WATCH_UNIT_SHIFT) - 1u) >> WATCH_UNIT_SHIFT;
    if (s_units_used + units > WATCH_TOTAL_UNITS) {
        return;
    }
    watch_region *r = &s_regions[s_region_count++];
    r->base = (uintptr_t)memory;
    r->size = (uint32_t)size_bytes;
    r->first_unit = s_units_used;
    r->units = units;
    s_units_used += units;
}

uint32_t kj_vram_watch_now(void) {
    return s_now;
}

void NitroPort_TexMemoryWritten(const void *dest, uint32_t size_bytes) {
    const uintptr_t begin = (uintptr_t)dest;
    const uintptr_t end = begin + size_bytes < begin ? UINTPTR_MAX : begin + size_bytes;

    if (size_bytes == 0u) {
        return;
    }
    for (uint32_t r = 0; r < s_region_count; ++r) {
        const watch_region *reg = &s_regions[r];
        const uintptr_t limit = reg->base + reg->size;

        if (begin >= limit || end <= reg->base) {
            continue;
        }
        const uintptr_t lo = begin < reg->base ? 0u : begin - reg->base;
        const uintptr_t hi = (end > limit ? limit : end) - 1u - reg->base;
        uint32_t *stamps = &s_stamps[reg->first_unit];

        ++s_now;
        for (uint32_t unit = (uint32_t)lo >> WATCH_UNIT_SHIFT;
             unit <= (uint32_t)hi >> WATCH_UNIT_SHIFT; ++unit) {
            stamps[unit] = s_now;
        }
    }
}

uint32_t kj_vram_watch_latest(const void *range, uint32_t size_bytes) {
    const uintptr_t begin = (uintptr_t)range;
    const uintptr_t end = begin + size_bytes;

    if (range == NULL || size_bytes == 0u || end < begin) {
        return KJ_VRAM_UNWATCHED;
    }
    for (uint32_t r = 0; r < s_region_count; ++r) {
        const watch_region *reg = &s_regions[r];
        if (begin < reg->base || end > reg->base + reg->size) {
            continue;
        }
        const uint32_t first = (uint32_t)((begin - reg->base) >> WATCH_UNIT_SHIFT);
        uint32_t last = (uint32_t)((end - 1u - reg->base) >> WATCH_UNIT_SHIFT);
        if (last >= reg->units) {
            last = reg->units - 1u;
        }
        uint32_t latest = 0;
        for (uint32_t unit = first; unit <= last; ++unit) {
            const uint32_t stamp = s_stamps[reg->first_unit + unit];
            if (stamp > latest) {
                latest = stamp;
            }
        }
        return latest;
    }
    return KJ_VRAM_UNWATCHED;
}
