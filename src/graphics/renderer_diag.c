/*
 * renderer_diag.c: cold renderer reporting. Formats one captured window;
 * owns no counter and never touches a GPU queue. The caller samples the
 * completed queue before capture, so attribution stays with the previous
 * submitted frame.
 */

#include "renderer_diag_internal.h"

#include "diagnostics/log.h"

#include <stdio.h>
#include <string.h>

int renderer_format_probe(char *dst, size_t cap, const renderer_diag *d) {
    if (cap == 0u) {
        return 0;
    }
    dst[0] = '\0'; /* a failed or zero-length format must not expose stack data */
    int used = snprintf(dst, cap, "[probe] per game frame:");
    if (used < 0) {
        return used;
    }
    for (unsigned i = 0; i < KJ_PROBE_SLOTS; ++i) {
        if ((size_t)used >= cap) {
            break; /* never form a pointer past the end of the buffer */
        }
        const uint32_t gf = d->game_frames != 0u ? d->game_frames : 600u;
        const int n = snprintf(dst + used, cap - (size_t)used, " %u: %.0f/%luus", i,
                               d->probe_ticks[i] * d->us, (unsigned long)(d->probe_calls[i] / gf));
        if (n < 0) {
            return n;
        }
        used += n;
    }
    if ((size_t)used >= cap && cap >= 4u) {
        memcpy(dst + cap - 4u, "...", 3u); /* NUL at cap-1 is left intact */
    }
    return used;
}

void renderer_diag_log(const renderer_diag *d) {
    const uint32_t gf = d->game_frames != 0u ? d->game_frames : 600u;
    kj_log("[scene] submissions %lu-%lu game %lu-%lu latest scene %lu; same scene %lu; "
           "empty submissions %lu; GPU queue complete game %lu scene %lu; "
           "LCD presentation unobserved (submission intervals are a proxy)",
           (unsigned long)d->frame_first, (unsigned long)d->frame_last,
           (unsigned long)d->window_first_game, (unsigned long)d->game_frame,
           (unsigned long)d->scene, (unsigned long)d->same_scene,
           (unsigned long)d->empty_submissions, (unsigned long)d->completed_game,
           (unsigned long)d->completed_scene);
    kj_log("[gpu] 600 frames: 2D screens skipped %lu, layers reused %lu rebuilt %lu, "
           "bg quads %lu obj quads %lu draws %lu spans %lu unsupported %lu dropped %lu, "
           "char KiB compared %lu, layout segments %lu, wide window sides %lu",
           (unsigned long)d->screens_skipped, (unsigned long)d->layers_reused,
           (unsigned long)d->layers_rebuilt, (unsigned long)d->bg_quads,
           (unsigned long)d->obj_quads, (unsigned long)d->draws, (unsigned long)d->spans,
           (unsigned long)d->unsupported, (unsigned long)d->dropped_quads,
           (unsigned long)(d->char_bytes_compared / 1024u), (unsigned long)d->layout_segments,
           (unsigned long)d->wide_windows);
    kj_log("[ds] per game frame (%lu game frames / 600 pictures): g3 fifo calls %lu "
           "(%lu fifo words, %lu direct words, %lu cmds), timer sync %.0f us (%llu calls), "
           "sound pump %.0f us, hblank %.0f us",
           (unsigned long)d->game_frames, (unsigned long)(d->g3_fifo_calls / gf),
           (unsigned long)(d->g3_fifo_words / gf), (unsigned long)(d->g3_direct_words / gf),
           (unsigned long)(d->g3_commands / gf), d->timer_sync_ticks * d->us,
           (unsigned long long)(d->timer_sync_calls / gf), d->sound_pump_us, d->hblank_us);
    kj_log("[ds] display lists: %lu replayed, %lu decoded, %lu uncacheable, %lu KiB retained",
           (unsigned long)d->dl_hits, (unsigned long)d->dl_misses, (unsigned long)d->dl_uncacheable,
           (unsigned long)(d->dl_bytes / 1024u));
    {
        char line[KJ_RENDERER_PROBE_BYTES];
        renderer_format_probe(line, sizeof(line), d);
        kj_log("%s", line);
    }
    kj_log("[pace] 600 frames: late V-blanks %lu, resyncs %lu, presents skipped %lu, held %lu",
           (unsigned long)d->late, (unsigned long)d->resyncs, (unsigned long)d->skipped_presents,
           (unsigned long)d->held_presents);
    kj_log("[gpu] 600 frames: atlas lookups %lu conversions %lu evictions %lu full %lu; "
           "pal checks %lu bumps %lu indices changed %lu conv pal-only %lu bytes %lu; "
           "3D batches %lu draws %lu tris %lu state skips %lu "
           "join groups %lu joined %lu (batches %lu) declined %lu "
           "tex uploads %lu tex bytes compared %lu "
           "tex full %lu unsupported %lu; box tests %lu culled %lu (far only %lu) window "
           "passes %lu pal compare KiB %lu pal copy KiB %lu pal generation bumps %lu "
           "format5 entries %lu; "
           "union calls %lu memcmps %lu appends %lu full %lu",
           (unsigned long)d->atlas_lookups, (unsigned long)d->atlas_conversions,
           (unsigned long)d->atlas_evictions, (unsigned long)d->atlas_full,
           (unsigned long)d->pal_checks, (unsigned long)d->pal_bumps,
           (unsigned long)d->pal_indices_changed, (unsigned long)d->conv_pal_only,
           (unsigned long)d->conv_bytes_changed, (unsigned long)d->batches,
           (unsigned long)d->g3d_draws, (unsigned long)d->triangles, (unsigned long)d->state_skips,
           (unsigned long)d->join_groups, (unsigned long)d->joined_groups,
           (unsigned long)d->joined_batches, (unsigned long)d->join_declined,
           (unsigned long)d->tex_uploads, (unsigned long)d->tex_bytes_compared,
           (unsigned long)d->tex_cache_full, (unsigned long)d->g3d_unsupported,
           (unsigned long)d->box_tests, (unsigned long)d->box_culled,
           (unsigned long)d->box_culled_far, (unsigned long)d->window_passes,
           (unsigned long)(d->palette_bytes_compared / 1024u),
           (unsigned long)(d->palette_bytes_copied / 1024u),
           (unsigned long)d->palette_generation_bumps, (unsigned long)d->format5_entries,
           (unsigned long)d->union_calls, (unsigned long)d->union_memcmps,
           (unsigned long)d->union_appends, (unsigned long)d->union_full);
    kj_log("[wide] 600 pictures: art key calls A %lu/%lu/%lu/%lu B %lu/%lu/%lu/%lu; "
           "input KiB map %lu char %lu pal %lu; key time %.0f us "
           "(retained reuse skips the key)",
           (unsigned long)d->wide_key_calls[0][0], (unsigned long)d->wide_key_calls[0][1],
           (unsigned long)d->wide_key_calls[0][2], (unsigned long)d->wide_key_calls[0][3],
           (unsigned long)d->wide_key_calls[1][0], (unsigned long)d->wide_key_calls[1][1],
           (unsigned long)d->wide_key_calls[1][2], (unsigned long)d->wide_key_calls[1][3],
           (unsigned long)(d->wide_key_map_bytes / 1024u),
           (unsigned long)(d->wide_key_char_bytes / 1024u),
           (unsigned long)(d->wide_key_pal_bytes / 1024u), (double)d->wide_key_ticks * d->us);
    kj_log("[gputime] 600 pictures: GSP us/picture P3D %lu PPF %lu PSC %lu (log %s); "
           "C3D completed queues %lu drawing ms avg %.2f max %.2f; cmdbuf use max %u%%",
           d->p3d, d->ppf, d->psc, d->perflog_valid ? "valid" : "baseline/unavailable",
           (unsigned long)d->completed_queues,
           d->completed_queues != 0u ? d->draw_ms_sum / (double)d->completed_queues : 0.0,
           d->draw_ms_max, (unsigned)d->cmdbuf_use);
}
