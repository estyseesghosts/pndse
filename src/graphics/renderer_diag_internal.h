/*
 * renderer_diag_internal.h: one reporting window as a plain snapshot.
 * Private to the renderer and its diagnostics formatter; no live renderer
 * state, GPU queues or resource ownership crosses this boundary.
 */
#ifndef KJ_RENDERER_DIAG_INTERNAL_H
#define KJ_RENDERER_DIAG_INTERNAL_H

#include "runtime/kj_bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 160 bytes was the original bounded line; truncation is now explicit. */
#define KJ_RENDERER_PROBE_BYTES 192u

typedef struct renderer_diag {
    uint32_t frame_first, frame_last, window_first_game, game_frame;
    uint32_t scene, same_scene, empty_submissions, completed_game, completed_scene;
    uint32_t game_frames;
    double us; /* microseconds per ARM11 tick, per game frame */

    uint32_t g3_fifo_calls, g3_fifo_words, g3_direct_words, g3_commands;
    uint32_t timer_sync_calls;
    uint64_t timer_sync_ticks;
    double sound_pump_us, hblank_us;
    uint32_t dl_hits, dl_misses, dl_uncacheable, dl_bytes;
    uint64_t probe_ticks[KJ_PROBE_SLOTS];
    uint32_t probe_calls[KJ_PROBE_SLOTS];

    uint32_t late, resyncs, skipped_presents, held_presents;

    uint32_t screens_skipped, layers_reused, layers_rebuilt;
    uint32_t bg_quads, obj_quads, draws, spans, unsupported, dropped_quads;
    uint32_t char_bytes_compared, layout_segments, wide_windows;
    uint32_t wide_key_calls[2][4];
    uint32_t wide_key_map_bytes, wide_key_char_bytes, wide_key_pal_bytes;
    uint64_t wide_key_ticks;

    uint32_t atlas_lookups, atlas_conversions, atlas_evictions, atlas_full;
    uint32_t pal_checks, pal_bumps, pal_indices_changed;
    uint32_t conv_pal_only, conv_bytes_changed;
    uint32_t batches, g3d_draws, triangles, state_skips;
    uint32_t join_groups, joined_groups, joined_batches, join_declined;
    uint32_t union_calls, union_memcmps, union_appends, union_full;
    uint32_t tex_uploads, tex_bytes_compared, tex_cache_full;
    uint32_t g3d_unsupported;
    uint32_t box_tests, box_culled, box_culled_far, window_passes;
    uint32_t palette_bytes_compared, palette_bytes_copied;
    uint32_t palette_generation_bumps, format5_entries;

    uint32_t p3d, ppf, psc;
    bool perflog_valid;
    uint32_t completed_queues;
    double draw_ms_sum, draw_ms_max, cmdbuf_use;
} renderer_diag;

/* Bounded, truncation-aware [probe] line. Returns the number of bytes that
 * would have been written (snprintf convention), so callers can detect
 * truncation without reading past the buffer. */
int renderer_format_probe(char *dst, size_t cap, const renderer_diag *d);

/* Format a captured snapshot. Never reads or resets renderer state. */
void renderer_diag_log(const renderer_diag *d);

#endif
