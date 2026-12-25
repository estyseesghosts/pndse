/*
 * kj_vram_watch.h: when was a piece of texture memory last written?
 *
 * The game writes the LCDC view of VRAM only through the SDK's copy, clear,
 * DMA and decompression functions, which all report to NitroPort_MemoryWritten.
 * A flat BG view is watched from the first bitmap background that reads it,
 * so a game without them pays for one region only. Each report stamps the 1 KiB units it touches. A
 * cache that compared a range at stamp S need not read it again while its latest stamp is not after
 * S.
 */
#ifndef KJ_VRAM_WATCH_H
#define KJ_VRAM_WATCH_H

#include <stddef.h>
#include <stdint.h>

/* Never a stamp: the range is not watched, so it has to be compared. */
#define KJ_VRAM_UNWATCHED UINT32_MAX

/* Watch the LCDC VRAM view (at most 0xA4000 bytes). Replaces all regions.
 * Only addresses are kept. Until this is called every range is
 * KJ_VRAM_UNWATCHED. */
void kj_vram_watch_init(const void *memory, size_t size_bytes);
/* Watch one more view (the flat BG VRAM a bitmap background reads). A view
 * already watched, or one past the region limit, is ignored. Every write
 * report tests each region, so add one only when a cache needs it. */
void kj_vram_watch_add(const void *memory, size_t size_bytes);
/* The stamp of the latest write anywhere. Read it before comparing. */
uint32_t kj_vram_watch_now(void);
/* The stamp of the latest write that touched the range's units. Ranges that
 * are not wholly inside one watched region are KJ_VRAM_UNWATCHED. */
uint32_t kj_vram_watch_latest(const void *range, uint32_t size_bytes);

#endif
