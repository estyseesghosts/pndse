/*
 * kj_vram_watch.c: see kj_vram_watch.h.
 */
#include "kj_vram_watch.h"

#include "nitro_port_gx3d.h"

#define WATCH_UNIT_SHIFT 10u
#define WATCH_MAX_BYTES 0xA4000u
#define WATCH_UNITS (WATCH_MAX_BYTES >> WATCH_UNIT_SHIFT)

static uint32_t s_stamps[WATCH_UNITS];
static uintptr_t s_base;
static uint32_t s_size;
static uint32_t s_now;

void kj_vram_watch_init(const void *memory, size_t size_bytes) {
    s_base = (uintptr_t)memory;
    s_size = size_bytes <= WATCH_MAX_BYTES ? (uint32_t)size_bytes : 0u;
}

uint32_t kj_vram_watch_now(void) {
    return s_now;
}

void NitroPort_TexMemoryWritten(const void *dest, uint32_t size_bytes) {
    const uintptr_t begin = (uintptr_t)dest;
    const uintptr_t limit = s_base + s_size;

    if (size_bytes == 0 || begin >= limit || (begin < s_base && size_bytes <= s_base - begin)) {
        return;
    }
    const uintptr_t first = begin < s_base ? 0u : begin - s_base;
    const uint32_t last =
        size_bytes > limit - begin ? s_size - 1u : (uint32_t)(begin + size_bytes - 1u - s_base);

    ++s_now;
    for (uint32_t unit = (uint32_t)first >> WATCH_UNIT_SHIFT; unit <= last >> WATCH_UNIT_SHIFT;
         ++unit) {
        s_stamps[unit] = s_now;
    }
}

uint32_t kj_vram_watch_latest(const void *range, uint32_t size_bytes) {
    const uintptr_t offset = (uintptr_t)range - s_base;

    if (size_bytes == 0 || offset >= s_size || size_bytes > s_size - offset) {
        return KJ_VRAM_UNWATCHED;
    }
    const uint32_t last = ((uint32_t)offset + size_bytes - 1u) >> WATCH_UNIT_SHIFT;
    uint32_t latest = 0;
    for (uint32_t unit = (uint32_t)offset >> WATCH_UNIT_SHIFT; unit <= last; ++unit) {
        if (s_stamps[unit] > latest) {
            latest = s_stamps[unit];
        }
    }
    return latest;
}
