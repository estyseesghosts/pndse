/*
 * kj_g3_diag.c: cold G3 diagnostics formatting.
 *
 * This module owns no incrementing counter. It receives an immutable snapshot
 * captured by kj_g3.c, formats it, and returns. Keeping the strings and rank
 * selection here leaves the hot geometry engine free of report formatting and
 * makes the capture/reset/log ordering explicit at the caller.
 */

#include "kj_g3_diag_internal.h"

#include <nitro_port.h>

void kj_g3_diag_log(const kj_g3_diag *d) {
#ifdef HGSS_PROFILE_OFF
    (void)d; /* all report lines are profile-only */
#else
    NitroPort_Log("[g3sample] random 1/64 FIFO calls: samples %lu total_ticks %llu decode_ticks "
                  "%llu replay_ticks %llu (block_copy_ticks %llu nested in replay, layout_ticks "
                  "%llu in the pre-replay state-list comparison); remainder includes "
                  "lookup/recording and probe overhead",
                  (unsigned long)d->sample_n, (unsigned long long)d->sample_total,
                  (unsigned long long)d->sample_decode, (unsigned long long)d->sample_replay,
                  (unsigned long long)d->sample_copy, (unsigned long long)d->sample_layout);
#ifdef KJ_G3_REPLAY_DIAG
    {
        const uint64_t accounted = d->sample_state_ticks + d->sample_vis_ticks +
                                   d->sample_palette_ticks + d->sample_tail_ticks + d->sample_copy +
                                   d->sample_compare_ticks + d->sample_capture_ticks +
                                   d->sample_dispatch_ticks;
        const uint64_t remainder = d->sample_replay > accounted ? d->sample_replay - accounted : 0;
        NitroPort_Log(
            "[g3replay] sampled replay ticks state %llu visibility %llu palette %llu "
            "tail %llu copy %llu compare %llu capture %llu dispatch %llu remainder %llu; "
            "stage samples %lu/%lu/%lu/%lu "
            "calls %lu execs %lu (one stage timed per sampled call; compare and capture on "
            "every sampled call, dispatch whenever the state stage was not selected)",
            (unsigned long long)d->sample_state_ticks, (unsigned long long)d->sample_vis_ticks,
            (unsigned long long)d->sample_palette_ticks, (unsigned long long)d->sample_tail_ticks,
            (unsigned long long)d->sample_copy, (unsigned long long)d->sample_compare_ticks,
            (unsigned long long)d->sample_capture_ticks,
            (unsigned long long)d->sample_dispatch_ticks, (unsigned long long)remainder,
            (unsigned long)d->sample_stage_counts[0], (unsigned long)d->sample_stage_counts[1],
            (unsigned long)d->sample_stage_counts[2], (unsigned long)d->sample_stage_counts[3],
            (unsigned long)d->sample_replay_calls, (unsigned long)d->sample_replay_execs);
    }
#endif
    NitroPort_Log("[dltop] top 20 by sampled total ticks; random 1/64; omitted samples %lu ticks "
                  "%llu; src NULL groups short calls; copy is inside replay; "
                  "reject bits: batch=1 shared=2 drops/split=4 "
                  "lit+matrix=8 swap=16 open-prim=32 import-source=64 import-palette=128",
                  (unsigned long)d->profile_overflow, (unsigned long long)d->profile_omitted_ticks);
    for (uint32_t i = 0; i < d->profile_top_count; ++i) {
        const dl_profile *p = &d->profile_top[i];
        NitroPort_Log("[dltop] src %p caller %p words %lu n %lu hits %lu swaps %lu-%lu "
                      "ticks total/decode/replay/copy/max %llu/%llu/%llu/%llu/%llu "
                      "copy_bytes %llu normals/misses %lu/%lu reject %lx rechecks %lu",
                      (const void *)p->source, (void *)p->caller, (unsigned long)p->words,
                      (unsigned long)p->samples, (unsigned long)p->hits,
                      (unsigned long)p->first_swap, (unsigned long)p->last_swap,
                      (unsigned long long)p->total, (unsigned long long)p->decode,
                      (unsigned long long)p->replay, (unsigned long long)p->copy,
                      (unsigned long long)p->max_ticks, (unsigned long long)p->copy_bytes,
                      (unsigned long)p->normals, (unsigned long)p->shade_misses,
                      (unsigned long)p->rejects, (unsigned long)p->rechecks);
    }
    NitroPort_Log(
        "[dllayout] compiled plans checks %lu steps %lu generic %lu rebuilds %lu keylogs %lu",
        (unsigned long)d->layout_checks, (unsigned long)d->layout_steps,
        (unsigned long)d->layout_generic, (unsigned long)d->layout_rebuilds,
        (unsigned long)d->key_logs);
    NitroPort_Log("[dlplan] live command plans calls %lu words %lu "
                  "(decode work, not retained vertex hits)",
                  (unsigned long)d->plan_calls, (unsigned long)d->plan_words);
    {
        const kj_g3_work *w = &d->work;
        const uint32_t frames = w->game_frames != 0u ? w->game_frames : 1u;
        const uint32_t pictures = w->pictures != 0u ? w->pictures : 1u;
        NitroPort_Log("[g3work] calls %lu words %lu (per game frame: calls %lu words %lu; "
                      "per picture: calls %lu words %lu); "
                      "paths live %lu never %lu state %lu block %lu plan %lu (verify %lu)",
                      (unsigned long)w->calls, (unsigned long)w->words,
                      (unsigned long)w->calls / frames, (unsigned long)w->words / frames,
                      (unsigned long)w->calls / pictures, (unsigned long)w->words / pictures,
                      (unsigned long)w->live_decodes, (unsigned long)w->never_decodes,
                      (unsigned long)w->state_hits, (unsigned long)w->block_hits,
                      (unsigned long)w->plan_calls, (unsigned long)w->verify_hits);
        NitroPort_Log("[g3work] emitted verts %lu indices %lu; ops hot %lu replay %lu; "
                      "block appends %lu cull skips %lu whole-list reuse %lu "
                      "prefix snaps %lu hits %lu ops %lu nosplit %lu impure %lu "
                      "cull-list snaps %lu hits %lu (counts, not time)",
                      (unsigned long)w->emitted_verts, (unsigned long)w->emitted_indices,
                      (unsigned long)w->hot_ops, (unsigned long)w->replay_ops,
                      (unsigned long)w->block_appends, (unsigned long)w->block_cull_skips,
                      (unsigned long)w->whole_list_reuse, (unsigned long)w->prefix_captures,
                      (unsigned long)w->prefix_hits, (unsigned long)w->prefix_events,
                      (unsigned long)w->prefix_nosplit, (unsigned long)w->prefix_impure,
                      (unsigned long)w->cull_list_captures, (unsigned long)w->cull_list_hits);
        NitroPort_Log("[g3memo] clip memo store fill %lu drop %lu clip fill %lu hits %lu miss %lu; "
                      "restore noop %lu; epoch bumps mode0 %lu state-apply %lu swap %lu "
                      "capture %lu total %lu; proj writes same %lu diff %lu; "
                      "stackops push %lu pop %lu store %lu restore %lu; "
                      "muls restore %lu mutate %lu proj %lu snapshot %lu none %lu; "
                      "restore unread %lu; id hit %lu miss %lu retag %lu; "
                      "scaled hit %lu miss %lu",
                      (unsigned long)w->clip_memo_store_fill,
                      (unsigned long)w->clip_memo_store_drop, (unsigned long)w->clip_memo_clip_fill,
                      (unsigned long)w->clip_memo_hits, (unsigned long)w->clip_memo_miss,
                      (unsigned long)w->restore_noop, (unsigned long)w->epoch_bump_mode0,
                      (unsigned long)w->epoch_bump_state_apply, (unsigned long)w->epoch_bump_swap,
                      (unsigned long)w->epoch_bump_capture, (unsigned long)w->epoch_bump_total,
                      (unsigned long)w->proj_write_same, (unsigned long)w->proj_write_diff,
                      (unsigned long)w->stackop_push, (unsigned long)w->stackop_pop,
                      (unsigned long)w->stackop_store, (unsigned long)w->stackop_restore,
                      (unsigned long)w->mul_reason_restore, (unsigned long)w->mul_reason_mutate,
                      (unsigned long)w->mul_reason_proj, (unsigned long)w->mul_reason_snapshot,
                      (unsigned long)w->mul_reason_none, (unsigned long)w->restore_unread,
                      (unsigned long)w->id_hit, (unsigned long)w->id_miss,
                      (unsigned long)w->id_retag, (unsigned long)w->scaled_hit,
                      (unsigned long)w->scaled_miss);
#if KJ_G3_POOL_OBSERVER
        /* Opt-in observer: omit the line when compiled out instead of
         * reporting unreported counters as zeros. */
        NitroPort_Log("[g3pool] files %lu content repeat %lu new %lu; "
                      "slot repeat %lu; distinct %lu",
                      (unsigned long)w->pool_files, (unsigned long)w->pool_content_repeat,
                      (unsigned long)w->pool_content_new, (unsigned long)w->pool_slot_repeat,
                      (unsigned long)w->pool_content_distinct);
#endif
        NitroPort_Log("[g3work] large lists replayed with unchanged words %lu "
                      "(true key misses %lu; misses rebuilt geometry for state churn)",
                      (unsigned long)w->same_words_key_hit, (unsigned long)w->same_words_key_miss);
    }
#ifdef KJ_G3_CULL
    NitroPort_Log("[g3cull] retained blocks tested %lu culled %lu (vertices %lu triangles %lu not "
                  "copied or drawn)",
                  (unsigned long)d->cull_tests, (unsigned long)d->cull_blocks,
                  (unsigned long)d->cull_verts, (unsigned long)d->cull_tris);
#endif
    NitroPort_Log("[g3capture] producer skips %lu (FIFO words %llu); swapped scenes captured %lu "
                  "discarded %lu; "
                  "discarded vertices %llu indices %llu (DS state/tests/counts still executed)",
                  (unsigned long)d->skipped_producers, (unsigned long long)d->skipped_producer_fifo,
                  (unsigned long)d->captured_scenes, (unsigned long)d->discarded_scenes,
                  (unsigned long long)d->discarded_vertices,
                  (unsigned long long)d->discarded_indices);
#endif /* HGSS_PROFILE_OFF */

    /* These two were previously printed in normal builds even though their
     * counters are compiled out there. Report them only with profiling on. */
#ifndef HGSS_PROFILE_OFF
    NitroPort_Log("[dlwhy] batch-in-block %lu shared-verts %lu straddle/drops %lu lit+matrix %lu "
                  "swap %lu open-prim %lu import-source %lu import-palette %lu flushes %lu",
                  (unsigned long)d->why[0], (unsigned long)d->why[1], (unsigned long)d->why[2],
                  (unsigned long)d->why[3], (unsigned long)d->why[4], (unsigned long)d->why[5],
                  (unsigned long)d->why[6], (unsigned long)d->why[7], (unsigned long)d->flushes);
    NitroPort_Log("[dlcov] bypass: small %lu split %lu open-begin %lu (begin first %lu)",
                  (unsigned long)d->cov[DLC_SMALL], (unsigned long)d->cov[DLC_SPLIT],
                  (unsigned long)d->cov[DLC_BEGIN], (unsigned long)d->cov[DLC_BEGIN_FIRST]);
    NitroPort_Log("[dlcov] words: short %lu new %lu changed %lu never %lu hit %lu keymiss %lu",
                  (unsigned long)d->cov[DLC_SHORT], (unsigned long)d->cov[DLC_NEW],
                  (unsigned long)d->cov[DLC_CHANGED], (unsigned long)d->cov[DLC_NEVER],
                  (unsigned long)d->cov[DLC_HIT], (unsigned long)d->cov[DLC_KEY]);
#endif
}
