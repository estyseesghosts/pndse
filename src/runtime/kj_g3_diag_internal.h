/*
 * kj_g3_diag_internal.h: private snapshot boundary between the live G3
 * engine, which owns the counters, and the cold reporting module, which only
 * formats captured values. Include only from src/runtime.
 *
 * No diagnostic counter is exposed as a mutable global: the engine copies
 * into this snapshot at the 600-frame boundary, resets its own counters once,
 * and hands the immutable snapshot to the formatter. Nothing here enters
 * kj_bridge.h, whose DS<->3DS layout is fixed.
 */
#ifndef KJ_G3_DIAG_INTERNAL_H
#define KJ_G3_DIAG_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Whole-list culling, on unless KJ_G3_NO_CULL. The replay part used to
 * define it alone, which left kj_g3_diag.c -- a separate translation unit
 * that only includes this header -- compiling its [g3cull] report line out
 * of every build, profile or not. Defining it here gives both units the
 * same switch (kj_g3.c reaches this header through kj_g3_internal.h). */
#if !defined(KJ_G3_NO_CULL)
#define KJ_G3_CULL
#endif

/* Frame matrix pool content observer. Opt in with -DKJ_G3_POOL_DIAG; off by
 * default, and HGSS_PROFILE_OFF always disables it. One derived switch keeps
 * the observer, its counters and its report line in step. */
#if defined(KJ_G3_POOL_DIAG) && !defined(HGSS_PROFILE_OFF)
#define KJ_G3_POOL_OBSERVER 1
#else
#define KJ_G3_POOL_OBSERVER 0
#endif

/* Bounded attribution of sampled FIFO calls; stored by the engine. */
#define DL_PROFILE_SLOTS 512u
#define KJ_G3_DIAG_TOP 20u

typedef struct dl_profile {
    const uint32_t *source;
    uintptr_t caller;
    size_t words;
    uint32_t samples, hits, rejects, rechecks, normals, shade_misses;
    uint32_t first_swap, last_swap;
    uint64_t total, decode, replay, copy, copy_bytes, max_ticks;
} dl_profile;

/* Word coverage of the cache: short lists, a new slot, changed contents,
 * proven uncacheable, replayed, recorded but missed on the entry key. */
enum {
    DLC_SHORT,
    DLC_SMALL,
    DLC_BEGIN,
    DLC_BEGIN_FIRST,
    DLC_SPLIT,
    DLC_NEW,
    DLC_CHANGED,
    DLC_NEVER,
    DLC_HIT,
    DLC_KEY,
    DLC_COUNT
};

/* Units and reset semantics (all fields are cumulative for one 600-frame
 * window and reset exactly once, immediately after capture):
 *
 *   dl_hits/misses/uncacheable  list decisions (counts)
 *   dl_bytes                    arena bytes currently handed out (occupancy,
 *                               not cumulative; not reset)
 *   flushes                     wholesale arena/cache flushes (count)
 *   sample_n                    sampled FIFO calls, random 1/64 (count)
 *   sample_*_ticks              ARM11 system ticks; copy is nested in replay,
 *                               layout in the pre-replay state-list check.
 *                               compare (snapshot-hit word compare), capture
 *                               (miss-path memcpy plus dl_state_capture) and
 *                               dispatch (per-event replay_exec loops) also sit
 *                               inside replay, disjoint from the rotating stage
 *   profile_top/top_count       top sampled calls by total ticks (snapshot)
 *   profile_overflow/omitted    samples and ticks omitted by the bounded table
 *   layout_*                    command-plan checks/steps/rebuilds (counts)
 *   plan_calls/words            live command plans: decode work, not hits
 *   cull_*                      retained blocks/vertices/triangles tested and
 *                               culled (counts)
 *   skipped_producers           producer calls skipped (count)
 *   skipped_producer_fifo       their FIFO words (count)
 *   captured/discarded_scenes   swapped scenes (counts)
 *   discarded_vertices/indices  discarded geometry (counts)
 *   why[8]                      unrecordable reasons (counts)
 *   cov[DLC_COUNT]              word coverage per bypass/hit category (words)
 */
/* Mutually exclusive work census. Compiled out with HGSS_PROFILE_OFF: a normal
 * build has neither the counters, the branches nor the storage. `calls` is
 * split by the terminal path of one FIFO call; `verify_hits` is a subset of
 * `block_hits` when KJ_DL_VERIFY is built. The two denominators are supplied
 * once per reporting window, never measured inside the hot loop. */
#ifndef HGSS_PROFILE_OFF
typedef struct kj_g3_work {
    uint32_t calls, words;
    uint32_t live_decodes, never_decodes, state_hits, block_hits, plan_calls, plan_hits;
    uint32_t verify_hits;
    uint32_t emitted_verts, emitted_indices;
    uint32_t hot_ops, replay_ops;
    uint32_t block_appends, block_cull_skips, whole_list_reuse;
    /* Mixed-list leading state run: snapshots captured and hits, the state
     * events a hit did not execute, and why a run was refused (no clean
     * split at a vertex command / not made of absolute setters). */
    uint32_t prefix_captures, prefix_hits, prefix_events, prefix_nosplit, prefix_impure;
    /* Whole-list cull shortcut: snapshots captured lazily and shortcuts
     * taken (their blocks are already in block_cull_skips). */
    uint32_t cull_list_captures, cull_list_hits;
    /* Large lists (>=512 words) whose command words are byte-identical to
     * the recording, split by the dependency-key outcome: hit = replayed
     * unchanged, miss = geometry rebuilt for state churn. */
    uint32_t same_words_key_hit, same_words_key_miss;
    /* Diagnostic counters for the clip-product memo, matrix id epochs and
     * position-mode stack opcodes (all profile-gated at their increment sites). */
    uint32_t clip_memo_store_fill, clip_memo_store_drop, clip_memo_clip_fill;
    uint32_t clip_memo_hits, clip_memo_miss, restore_noop;
    uint32_t epoch_bump_mode0, epoch_bump_state_apply, epoch_bump_swap;
    uint32_t epoch_bump_capture, epoch_bump_total;
    uint32_t proj_write_same, proj_write_diff;
    uint32_t stackop_push, stackop_pop, stackop_store, stackop_restore;
    /* Clip-product muls by the dirtying reason, restores whose product was
     * never read, and matrix-id memo hit/miss/retag rates. */
    uint32_t mul_reason_restore, mul_reason_mutate, mul_reason_proj;
    uint32_t mul_reason_snapshot, mul_reason_none;
    uint32_t restore_unread;
    uint32_t id_hit, id_miss, id_retag;
    /* The same for a restored matrix that MTX_SCALE changed next. */
    uint32_t scaled_hit, scaled_miss;
#if KJ_G3_POOL_OBSERVER
    /* Frame matrix list filings: content repeated from the previous
     * SWAP_BUFFERS window and palette-slot stability for that repeated
     * content. Hash collisions and bucket evictions make these counts
     * approximate. */
    uint32_t pool_files, pool_content_repeat, pool_content_new;
    uint32_t pool_slot_repeat, pool_content_distinct;
#endif
    uint32_t game_frames, pictures;
} kj_g3_work;
#endif

typedef struct kj_g3_diag {
    uint32_t dl_hits, dl_misses, dl_uncacheable, dl_bytes, flushes;
    uint32_t sample_n;
    uint64_t sample_total, sample_decode, sample_replay, sample_copy, sample_layout;
    /* Populated only when KJ_G3_REPLAY_DIAG is compiled in. */
    uint64_t sample_state_ticks, sample_vis_ticks;
    uint64_t sample_palette_ticks, sample_tail_ticks;
    uint64_t sample_compare_ticks, sample_capture_ticks, sample_dispatch_ticks;
    uint32_t sample_stage_counts[4];
    uint32_t sample_replay_calls, sample_replay_execs;
    dl_profile profile_top[KJ_G3_DIAG_TOP];
    uint32_t profile_top_count, profile_overflow;
    uint64_t profile_omitted_ticks;
    uint32_t layout_checks, layout_steps, layout_generic, layout_rebuilds, key_logs;
    uint32_t plan_calls, plan_words;
    uint32_t cull_tests, cull_blocks, cull_verts, cull_tris;
    uint32_t skipped_producers;
    uint64_t skipped_producer_fifo;
    uint32_t captured_scenes, discarded_scenes;
    uint64_t discarded_vertices, discarded_indices;
    uint32_t why[8];
    uint32_t cov[DLC_COUNT];
#ifndef HGSS_PROFILE_OFF
    kj_g3_work work;
#endif
} kj_g3_diag;

/* Implemented in kj_g3.c, where the incremented counters live. Capture only
 * copies; reset only zeroes. Neither logs. */
void kj_g3_diag_capture(kj_g3_diag *out);
void kj_g3_diag_reset(void);

/* Supplies the two denominators for the g3work line once per window, before
 * capture. game_frames is the H-blank walk count; pictures is the fixed
 * 600-submission reporting window. Never called from the hot path. */
#ifndef HGSS_PROFILE_OFF
void kj_g3_diag_note_window(uint32_t game_frames, uint32_t pictures);
#endif

/* Implemented in kj_g3_diag.c. Formats an already captured snapshot; never
 * reads or resets a live counter. */
void kj_g3_diag_log(const kj_g3_diag *snap);

#endif
