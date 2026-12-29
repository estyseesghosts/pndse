/*
 * renderer.c: frame ownership and submission (3DS side).
 *
 * kj_ctr_publish_frame runs on the game thread at the frame boundary. It
 * waits for the previous GPU frame (so every GPU-visible buffer the
 * renderer owns is free to rewrite), translates the coherent DS state into
 * PICA commands for each screen, and submits. The game then continues while
 * the GPU works; nothing reads DS memory after this function returns.
 *
 * Screen mapping: top 400x240 shows a 320x192 logical canvas
 * (DS 256x192 plus 32 logical columns each side) at 1.25x; bottom 320x240
 * shows the DS's 256x192 at 1.25x. Only the screen whose engine output
 * changed is redrawn and transferred.
 */

#include "graphics/renderer.h"
#include "graphics/renderer_diag_internal.h"

#include "app/app.h"
#include "app/config.h"
#include "app/script.h"
#include "app/speed.h"
#include "diagnostics/dump.h"
#include "diagnostics/log.h"
#include "diagnostics/perf.h"
#include "graphics/capture/capture.h"
#include "runtime/kj_capture_rules.h"
#include "graphics/g2d/bitmap.h"
#include "graphics/g2d/g2d.h"
#include "graphics/g3d/g3d.h"
#include "graphics/g3d/textures.h"
#include "graphics/pica/gpu.h"
#include "graphics/pica/targets.h"
#include "graphics/resources/atlas.h"
#include "graphics/world_view.h"
#include "runtime/kj_bridge.h"
#include "runtime/kj_port.h"
#include "runtime/kj_field_view.h"
#include "runtime/kj_g3.h"

#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define CMDBUF_BYTES (512 * 1024)

static bool s_ready;
static bool s_c3d_ready;
static bool s_targets_ready;
static bool s_g3_ready;
static bool s_g2d_ready;
static bool s_g3d_ready;
/* The renderer owns the four G3 vertex/index buffers for the life of the
 * program; kj_g3.c borrows them. Keeping them here (rather than in a local
 * kj_g3_storage during init) makes partial initialization cleanable. */
static kj_g3_vertex *s_g3_verts[2];
static uint16_t *s_g3_indices[2];

static void renderer_free_g3_storage(void);

static bool renderer_alloc_g3_storage(void) {
    for (int i = 0; i < 2; ++i) {
        s_g3_verts[i] = linearAlloc(sizeof(kj_g3_vertex) * KJ_G3_MAX_VERTS);
        s_g3_indices[i] = linearAlloc(sizeof(uint16_t) * KJ_G3_MAX_INDICES);
        if (s_g3_verts[i] == NULL || s_g3_indices[i] == NULL) {
            renderer_free_g3_storage();
            return false;
        }
    }
    return true;
}

static void renderer_free_g3_storage(void) {
    for (int i = 0; i < 2; ++i) {
        if (s_g3_verts[i] != NULL) {
            linearFree(s_g3_verts[i]);
            s_g3_verts[i] = NULL;
        }
        if (s_g3_indices[i] != NULL) {
            linearFree(s_g3_indices[i]);
            s_g3_indices[i] = NULL;
        }
    }
}

#ifndef HGSS_PROFILE_OFF
static uint32_t s_frames;
static uint32_t s_skipped_presents;
static uint32_t s_held_presents; /* waited for the previous picture to be shown */
#endif
static bool s_skipped_last; /* the previous publish skipped its picture */
static bool s_skip_capture; /* committed before this picture's game work */
static kj_picture_cadence s_picture_cadence;
static bool s_cadence_due; /* this publish's cadence observation */

bool kj_ctr_capture_next_frame(bool capture_armed) {
    /* Coffeepot frame-pacing.md: skip building an unstarted picture, keep
     * the tick, never twice in a row. Scripts require every captured frame.
     * A picture a display capture needs is never skipped (kj_capture_rules.h).
     * With the port's 30 Hz option, an established one-VBlank publish cadence
     * adds the alternate dry slot; field 2+ V-blank publishes and fallback
     * publishes never gain one. */
    bool skip = kj_capture_skip_picture_cadence(capture_armed, kj_pacing_behind(), s_skipped_last,
                                                kj_script_active(), kj_speed_now(), s_cadence_due);
#ifdef KJ_TEST_SKIP_CAPTURE
    /* Alternating dry ticks for scripted producer correctness QA; a capture
     * frame still runs. */
    if (!capture_armed) {
        skip = !s_skipped_last;
    }
#endif
    s_skip_capture = skip;
    return !skip;
}

/* GPU-side time per 600 pictures (coffeepot performance.md, "Per-operation
 * GPU times": P3D is command-list execution, PPF display transfers, PSC
 * memory fills; C3D_GetDrawingTime is sampled after the next FrameBegin
 * wait and associated with the preceding non-empty submission). */
#ifndef HGSS_PROFILE_OFF
static bool s_perflog_on;
static bool s_perflog_valid;
static uint64_t s_perflog_tick;
static GSPGPU_PerfLog s_perflog_prev;
static float s_draw_ms_sum;
static float s_draw_ms_max;
static float s_cmdbuf_max;
static bool s_queue_pending;
static uint32_t s_queue_game, s_queue_scene;
static uint32_t s_completed_game, s_completed_scene, s_completed_queues;
static uint32_t s_empty_submissions, s_same_scene, s_previous_scene;
static uint32_t s_window_first_game;
#endif

bool kj_renderer_init(void) {
    kj_picture_cadence_init(&s_picture_cadence);
    s_cadence_due = false;
    if (!C3D_Init(CMDBUF_BYTES)) {
        kj_log("[gpu] C3D_Init failed");
        return false;
    }
    s_c3d_ready = true;
    if (!kj_targets_init()) {
        goto fail;
    }
    s_targets_ready = true;
    kj_field_view_configure((uint32_t)kj_config_field_scale(), (uint32_t)kj_targets_world_mode());
    kj_log("[gpu] field view requested %s, configured %s",
           kj_config_scale_name(kj_config_field_scale()),
           kj_config_scale_name(kj_targets_world_mode()));
    if (!renderer_alloc_g3_storage()) {
        kj_log("[gpu] out of linear memory for 3D storage");
        goto fail;
    }
    {
        kj_g3_storage st;
        for (int i = 0; i < 2; ++i) {
            st.verts[i] = s_g3_verts[i];
            st.indices[i] = s_g3_indices[i];
        }
        kj_g3_init(&st);
        s_g3_ready = true;
        kj_g3_set_wide(true);
    }
    if (!kj_g2d_init()) {
        goto fail;
    }
    s_g2d_ready = true;
    if (!kj_g3d_init()) {
        goto fail;
    }
    s_g3d_ready = true;
    if (!kj_capture_init()) {
        goto fail;
    }
#ifndef HGSS_PROFILE_OFF
    s_perflog_on =
        R_SUCCEEDED(GSPGPU_SetPerfLogMode(true)) && R_SUCCEEDED(GSPGPU_GetPerfLog(&s_perflog_prev));
#endif
    s_ready = true;
    kj_log("[gpu] renderer ready (linear free %lu KiB, VRAM free %lu KiB)",
           (unsigned long)(linearSpaceFree() / 1024), (unsigned long)(vramSpaceFree() / 1024));
    return true;

fail:
    /* Unwind only the stages that actually succeeded. It is also legal to
     * call kj_renderer_exit() after a later failure: every stage records its
     * own readiness. */
    kj_renderer_exit();
    return false;
}

void kj_renderer_exit(void) {
    s_ready = false;
    kj_field_view_reset();
    /* The PICA may still read the buffers freed below: wait for the GPU
     * exactly as the normal frame loop does before tearing anything down. */
    if (s_targets_ready) {
        C3D_FrameBegin(0);
        C3D_FrameEnd(0);
    }
    if (s_g3d_ready) {
        kj_g3d_exit();
        s_g3d_ready = false;
    }
    kj_capture_exit();
    if (s_g2d_ready) {
        kj_g2d_exit();
        s_g2d_ready = false;
    }
    if (s_g3_ready) {
        kj_g3_shutdown();
        s_g3_ready = false;
    }
    renderer_free_g3_storage();
    if (s_targets_ready) {
        kj_targets_exit();
        s_targets_ready = false;
    }
    if (s_c3d_ready) {
        C3D_Fini();
        s_c3d_ready = false;
    }
}

/* Frame-local values derived once per present. This is deliberately not a
 * renderer context: it lives on the stack for one kj_ctr_publish_frame call
 * and carries no persistent state. */
typedef struct present_frame {
    const kj_frame_input *in;
    uint32_t game_frame;
    uint32_t scene_serial;
    int top_engine;
} present_frame;

/* The previous publish's queue completes during FrameBegin's wait. Coffeepot
 * performance.md: C3D's drawing timer then belongs to that preceding
 * non-empty submission; empty submissions leave it unchanged and must not
 * count it again. */
static void renderer_complete_previous_queue(void) {
#ifndef HGSS_PROFILE_OFF
    if (s_queue_pending) {
        const float draw_ms = C3D_GetDrawingTime();
        s_draw_ms_sum += draw_ms;
        if (draw_ms > s_draw_ms_max) {
            s_draw_ms_max = draw_ms;
        }
        ++s_completed_queues;
        s_completed_game = s_queue_game;
        s_completed_scene = s_queue_scene;
        s_queue_pending = false;
    }
#endif
}

/* Start one frame's retained/frame state. Order matters: the 2D layer caches
 * are published before any draw. */
static void renderer_prepare_frame(const present_frame *f) {
    kj_gpu_quads_reset();
    kj_atlas_begin_frame();
    kj_bitmap_begin_frame();
    kj_capture_begin_frame(f->in);
    kj_g2d_begin_frame();
    kj_g3d_set_frame(f->in->g3);
    /* Derive the top screen's world projection from the authoritative field
     * view committed at publication. Non-field scenes always use legacy. */
    {
        const kj_field_view_desc *fv = kj_field_view_current();
        const kj_field_scale mode = fv->effective_mode == KJ_FIELD_VIEW_2X ? KJ_FIELD_SCALE_2X
                                    : fv->effective_mode == KJ_FIELD_VIEW_1X
                                        ? KJ_FIELD_SCALE_1X
                                        : KJ_FIELD_SCALE_LEGACY;
        kj_world_view_init_display(&kj_target_get(KJ_SCREEN_TOP)->world, mode);
    }
    kj_tex_begin_frame(f->in);
}

/* Engine A (and the 3D layer) is on the screen POWCNT1 says. */
/* One arrow for 2x and two for 4x, in the corner of the upper screen. */
static void draw_speed_marker(void) {
    enum { LEFT = 8, TOP = 8, HALF = 7, STEP = 10, EDGE = 1 };
    const uint32_t k_white = 0xFFFFFFFFu, k_black = 0xFF000000u;
    const unsigned speed = kj_speed_now();
    kj_g2d_rect rects[2 * 2 * (HALF + EDGE)];
    int count = 0;

    if (speed < 2u) {
        return;
    }
    const int arrows = speed > 2u ? 2 : 1;
    for (int pass = 0; pass < 2; ++pass) {
        const int edge = pass == 0 ? EDGE : 0;
        for (int arrow = 0; arrow < arrows; ++arrow) {
            const int x = LEFT + arrow * STEP;
            for (int column = -edge; column < HALF; ++column) {
                const int height = HALF - (column > 0 ? column : 0) + edge;
                rects[count++] =
                    (kj_g2d_rect){x + column, TOP + HALF - height, x + column + 1 + edge,
                                  TOP + HALF + height, pass == 0 ? k_black : k_white};
            }
        }
    }
    kj_g2d_fill_rects(KJ_SCREEN_TOP, rects, count);
}

static void renderer_draw_screens(const present_frame *f) {
    kj_screen_draw(KJ_SCREEN_TOP, f->top_engine, f->in);
    draw_speed_marker();
    if (kj_port.draw_lower_screen == NULL || !kj_port.draw_lower_screen(f->in, f->top_engine ^ 1)) {
        kj_screen_draw(KJ_SCREEN_BOTTOM, f->top_engine ^ 1, f->in);
    }
    /* The capture runs after both screens are drawn, so a VRAM-display
     * screen shows the previous capture (the front texture) while the new
     * picture is rendered into the bank's other texture. */
    kj_capture_run(f->in);
}

static void renderer_record_submission(const present_frame *f) {
    (void)f;
#ifndef HGSS_PROFILE_OFF
    s_queue_pending =
        kj_target_get(KJ_SCREEN_TOP)->rt->used || kj_target_get(KJ_SCREEN_BOTTOM)->rt->used;
    s_empty_submissions += !s_queue_pending;
    s_queue_game = f->game_frame;
    s_queue_scene = f->scene_serial;
    if (s_frames % 600u == 0u) {
        s_window_first_game = f->game_frame;
    }
    s_same_scene += s_frames != 0u && s_queue_scene == s_previous_scene;
    s_previous_scene = s_queue_scene;
#endif
}

/* The existing 600-submission diagnostics. Semantics are unchanged: this
 * runs after the frame is submitted and reports the window that just closed.
 * It is a separate helper because it has no effect on rendering; keep the
 * order inside it identical to the pre-cleanup code. */
#ifndef HGSS_PROFILE_OFF
/* Collect one 600-picture window into a plain snapshot. The module take_*
 * helpers keep their established capture-and-reset contract; renderer-local
 * counters are copied here and cleared once by renderer_diag_reset_window().
 * The completed-queue drawing time is read here, before the reset, so it
 * remains attributed to the previously submitted frame. */
static void renderer_diag_collect(renderer_diag *out, const present_frame *f) {
    memset(out, 0, sizeof(*out));
    out->frame_first = s_frames - 599u;
    out->frame_last = s_frames;
    out->window_first_game = s_window_first_game;
    out->game_frame = f->game_frame;
    out->scene = s_queue_scene;
    out->same_scene = s_same_scene;
    out->empty_submissions = s_empty_submissions;
    out->completed_game = s_completed_game;
    out->completed_scene = s_completed_scene;

    kj_g2d_stats g;
    kj_g3d_stats d;
    kj_atlas_stats a;
    kj_g2d_take_stats(&g);
    kj_g3d_take_stats(&d);
    kj_atlas_take_stats(&a);
    out->screens_skipped = g.skipped_screens;
    out->layers_reused = g.reused_layers;
    out->layers_rebuilt = g.rebuilt_layers;
    out->bg_quads = g.bg_quads;
    out->obj_quads = g.obj_quads;
    out->draws = g.draws;
    out->spans = g.spans;
    out->unsupported = g.unsupported_modes;
    out->dropped_quads = g.dropped_quads;
    out->char_bytes_compared = g.char_bytes_compared;
    out->layout_segments = g.layout_segments;
    out->wide_windows = g.wide_windows;
    memcpy(out->wide_key_calls, g.wide_key_calls, sizeof(out->wide_key_calls));
    out->wide_key_map_bytes = g.wide_key_map_bytes;
    out->wide_key_char_bytes = g.wide_key_char_bytes;
    out->wide_key_pal_bytes = g.wide_key_pal_bytes;
    out->wide_key_ticks = g.wide_key_ticks;

    kj_ds_profile dp;
    kj_ds_take_profile(&dp);
    /* One H-blank walk runs per game frame, so walks is the denominator even
     * when pictures were skipped. */
    out->game_frames = dp.hblank_walks != 0u ? dp.hblank_walks : 600u;
    out->us = 1000000.0 / SYSCLOCK_ARM11 / (double)out->game_frames;
    out->g3_fifo_calls = dp.g3_fifo_calls;
    out->g3_fifo_words = dp.g3_fifo_words;
    out->g3_direct_words = dp.g3_direct_words;
    out->g3_commands = dp.g3_commands;
    out->timer_sync_calls = dp.timer_sync_calls;
    out->timer_sync_ticks = dp.timer_sync_ticks;
    out->sound_pump_us = dp.sound_pump_ticks * out->us;
    out->hblank_us = dp.hblank_ticks * out->us;
    out->dl_hits = dp.dl_hits;
    out->dl_misses = dp.dl_misses;
    out->dl_uncacheable = dp.dl_uncacheable;
    out->dl_bytes = dp.dl_bytes;
    memcpy(out->probe_ticks, dp.probe_ticks, sizeof(out->probe_ticks));
    memcpy(out->probe_calls, dp.probe_calls, sizeof(out->probe_calls));

    out->skipped_presents = s_skipped_presents;
    out->held_presents = s_held_presents;
    kj_pacing_stats(&out->late, &out->resyncs);

    out->atlas_lookups = a.lookups;
    out->atlas_conversions = a.conversions;
    out->atlas_evictions = a.evictions;
    out->atlas_full = a.full;
    out->pal_checks = a.pal_checks;
    out->pal_bumps = a.pal_bumps;
    out->pal_indices_changed = a.pal_indices_changed;
    out->conv_pal_only = a.conv_pal_only;
    out->conv_bytes_changed = a.conv_bytes_changed;
    out->batches = d.batches;
    out->g3d_draws = d.draws;
    out->triangles = d.triangles;
    out->state_skips = d.state_skips;
    out->join_groups = d.join_groups;
    out->joined_groups = d.joined_groups;
    out->joined_batches = d.joined_batches;
    out->join_declined = d.join_declined;
    out->union_calls = d.union_calls;
    out->union_memcmps = d.union_memcmps;
    out->union_appends = d.union_appends;
    out->union_full = d.union_full;
    out->tex_uploads = d.tex_uploads;
    out->tex_bytes_compared = d.tex_bytes_compared;
    out->tex_cache_full = d.tex_cache_full;
    out->g3d_unsupported = d.unsupported;
    out->box_tests = d.box_tests;
    out->box_culled = d.box_culled;
    out->box_culled_far = d.box_culled_far;
    out->window_passes = d.window_passes;
    out->palette_bytes_compared = d.palette_bytes_compared;
    out->palette_bytes_copied = d.palette_bytes_copied;
    out->palette_generation_bumps = d.palette_generation_bumps;
    out->format5_entries = d.format5_entries;

    {
        GSPGPU_PerfLog now;
        unsigned long p3d = 0, ppf = 0, psc = 0;

        const uint64_t perf_tick = svcGetSystemTick();
        const uint64_t wall_us = (perf_tick - s_perflog_tick) * 1000000u / SYSCLOCK_ARM11;
        bool valid = false;
        if (s_perflog_on && R_SUCCEEDED(GSPGPU_GetPerfLog(&now))) {
            valid = s_perflog_valid;
            /* Differences of the running totals (unsigned, so a wrap
             * still subtracts correctly), per picture. */
            p3d = (now.entries[GSPGPU_EVENT_P3D].totalDurationUs -
                   s_perflog_prev.entries[GSPGPU_EVENT_P3D].totalDurationUs) /
                  600u;
            ppf = (now.entries[GSPGPU_EVENT_PPF].totalDurationUs -
                   s_perflog_prev.entries[GSPGPU_EVENT_PPF].totalDurationUs) /
                  600u;
            psc = (now.entries[GSPGPU_EVENT_PSC0].totalDurationUs -
                   s_perflog_prev.entries[GSPGPU_EVENT_PSC0].totalDurationUs +
                   now.entries[GSPGPU_EVENT_PSC1].totalDurationUs -
                   s_perflog_prev.entries[GSPGPU_EVENT_PSC1].totalDurationUs) /
                  600u;
            /* Each operation engine is serial. Its total cannot exceed
             * the wall interval (PSC is the sum of two fill engines).
             * Reject counter resets/torn reads instead of presenting a
             * nearly-2^32 unsigned difference as GPU work. */
            if (p3d > wall_us / 600u + 1u || ppf > wall_us / 600u + 1u ||
                psc > 2u * (wall_us / 600u + 1u)) {
                valid = false;
            }
            s_perflog_tick = perf_tick;
            s_perflog_prev = now;
            s_perflog_valid = true;
        } else {
            s_perflog_valid = false;
        }
        /* Discard the first window: GSP start timestamps survive enable,
         * and the first observed P3D total was nonsensical on O3DS log 3.
         * A failed read also requires a fresh baseline. */
        if (!valid) {
            p3d = ppf = psc = 0;
        }
        out->p3d = p3d;
        out->ppf = ppf;
        out->psc = psc;
        out->perflog_valid = valid;
    }

    out->completed_queues = s_completed_queues;
    out->draw_ms_sum = s_draw_ms_sum;
    out->draw_ms_max = s_draw_ms_max;
    out->cmdbuf_use = s_cmdbuf_max * 100.0f;
}

/* Clear the renderer-local counters exactly once, after they were copied. */
static void renderer_diag_reset_window(void) {
    s_same_scene = 0;
    s_empty_submissions = 0;
    s_skipped_presents = 0;
    s_held_presents = 0;
    s_draw_ms_sum = 0.0f;
    s_draw_ms_max = 0.0f;
    s_cmdbuf_max = 0.0f;
    s_completed_queues = 0;
}
#endif /* HGSS_PROFILE_OFF */

/* The 600-submission report runs after the frame is submitted and reports the
 * window that just closed. It is formatting only; phase ordering is owned by
 * kj_ctr_publish_frame and is unchanged. */
static void renderer_report_window(const present_frame *f) {
    (void)f;
#ifndef HGSS_PROFILE_OFF
    if (s_frames % 600u == 0u) {
        renderer_diag snapshot;
        renderer_diag_collect(&snapshot, f);
        renderer_diag_reset_window();
        renderer_diag_log(&snapshot);
    }
#endif
}

/* Test directives: deterministic per-frame capture. */
static void renderer_run_test_directives(const present_frame *f) {
    if (kj_script_dump(f->game_frame)) {
        char path[96];
        snprintf(path, sizeof(path), "%s/dumps", kj_port.sd_root);
        mkdir(path, 0777);
        snprintf(path, sizeof(path), "%s/dumps/f%05lu.kjd", kj_port.sd_root,
                 (unsigned long)f->game_frame);
        kj_dump_frame(path, f->in);
    }
    const uint32_t hold = kj_script_freeze(f->game_frame);
    if (hold > 0) {
        kj_log("[script] holding game frame %lu for %lu s", (unsigned long)f->game_frame,
               (unsigned long)hold);
        for (uint32_t v = 0; v < hold * 60u && aptMainLoop(); ++v) {
            gspWaitForVBlank();
        }
    }
}

/* Wait until the screens show the previous picture. citro3d asks for the swap
 * when a queue completes, and GSP carries it out at the next V-blank (libctru
 * gspgpu.c, gspPresentBuffer). A game that is catching up can finish another
 * picture inside that refresh; its transfer would then land in the buffer
 * still being scanned out, which flickers, a tear Azahar does not model. The
 * count is bounded because no swap completes while another process owns the
 * screens. Returns false when a swap is still pending after that bounded
 * wait, so the caller skips the picture instead of submitting over it. */
static bool renderer_wait_shown(void) {
    static const GSPGPU_Event VBLANK[2] = {GSPGPU_EVENT_VBlank0, GSPGPU_EVENT_VBlank1};
    bool shown = true;

    for (unsigned screen = 0; screen < 2; ++screen) {
        for (unsigned i = 0; i < 3 && gspIsPresentPending(screen); ++i) {
#ifndef HGSS_PROFILE_OFF
            ++s_held_presents;
#endif
            gspWaitForEvent(VBLANK[screen], false);
        }
        if (gspIsPresentPending(screen)) {
            shown = false;
        }
    }
    return shown;
}

void kj_ctr_publish_frame(const kj_frame_input *in) {
    s_cadence_due = kj_picture_cadence_observe(&s_picture_cadence, kj_port.thirty_hz_pictures,
                                               in->vblank_count, in->fallback);
    if (!s_ready) {
        return;
    }
    present_frame f = {
        .in = in,
        .game_frame = in->game_frame,
        .scene_serial = in->g3 != NULL ? in->g3->serial : 0,
        .top_engine = in->engine_a_on_top ? 0 : 1,
    };
    kj_perf_publish_begin(f.scene_serial);
    /* The previous boundary committed this picture's capture decision
     * before game/geometry work. Apply that same decision here: a partial
     * dry scene must never be submitted after a late policy change.
     * Skip at most one picture in a row
     * (coffeepot PICA200/frame-pacing.md, "Skip the picture, keep the
     * tick"): an uncapped skip starved the screen on O3DS whenever the game
     * ran behind -- 1606 of 2206 Goldenrod pictures skipped, ~4 shown a
     * second while the game ran at half speed (o3ds-log-0, window 6). */
    if (s_skip_capture) {
        s_skipped_last = true;
#ifndef HGSS_PROFILE_OFF
        ++s_skipped_presents;
#endif
        kj_perf_present_skipped(f.game_frame);
        return;
    }
    s_skipped_last = false;

#ifndef HGSS_PROFILE_OFF
    uint64_t t = kj_perf_now();
#endif
    C3D_FrameBegin(0); /* waits for the previous frame's GPU work */
#ifndef HGSS_PROFILE_OFF
    const uint64_t swap_start = kj_perf_now();

    kj_perf_add(KJ_PERF_GPU_WAIT, swap_start - t);
#endif
    /* Report-only publish sub-stages (hot-path Defect 8): subsets of
     * PUBLISH timed at the existing call boundaries, never added into
     * the publish total (perf.c closes PUBLISH from publish_begin). The
     * dry-slot return above never reaches them, and add-at-close timing
     * leaves no open segment for present_skipped to leak. PUB_PREPARE
     * times renderer_prepare_frame alone. The bounded wait for the previous
     * swap is its own stage (PUB_SWAP), opened on the tick that closes
     * GPU_WAIT: it spans the previous-queue bookkeeping and that wait, so a
     * display wait is never read as prepare work. A picture skipped because
     * the swap stayed pending takes no window slot (present_skipped clears
     * the frame stages); its wait is counted in [pace] held instead. */
    renderer_complete_previous_queue();
    /* Skip the picture, keep the tick (coffeepot PICA200/frame-pacing.md):
     * if the previous swap is still pending after the bounded wait, do not
     * build or submit a picture that would land in a scanned-out buffer.
     * C3D_FrameEnd still closes the frame with no targets drawn, so citro3d
     * requests no swap. Skip at most one picture in a row. */
    if (!renderer_wait_shown()) {
        s_skipped_last = true;
#ifndef HGSS_PROFILE_OFF
        ++s_skipped_presents;
#endif
        C3D_FrameEnd(0);
        kj_perf_present_skipped(f.game_frame);
        return;
    }
#ifndef HGSS_PROFILE_OFF
    /* One tick read closes the swap wait and opens the prepare stage. */
    t = kj_perf_now();
    kj_perf_add(KJ_PERF_PUB_SWAP, t - swap_start);
#endif
    renderer_prepare_frame(&f); /* PUB_PREPARE covers this call alone */
#ifndef HGSS_PROFILE_OFF
    kj_perf_add(KJ_PERF_PUB_PREPARE, kj_perf_now() - t);
    t = kj_perf_now();
#endif
    renderer_draw_screens(&f);
#ifndef HGSS_PROFILE_OFF
    kj_perf_add(KJ_PERF_PUB_DRAW, kj_perf_now() - t);
    t = kj_perf_now();
#endif
    renderer_record_submission(&f);
#ifndef HGSS_PROFILE_OFF
    kj_perf_add(KJ_PERF_PUB_RECORD, kj_perf_now() - t);
#endif

#ifndef HGSS_PROFILE_OFF
    t = kj_perf_now();
#endif
    C3D_FrameEnd(0);
#ifndef HGSS_PROFILE_OFF
    kj_perf_add(KJ_PERF_SUBMIT, kj_perf_now() - t);
#endif
#ifndef HGSS_PROFILE_OFF
    {
        const float usage = C3D_GetCmdBufUsage();

        if (usage > s_cmdbuf_max) {
            s_cmdbuf_max = usage;
        }
    }
    ++s_frames;
#endif
    /* Measurement honesty (P8): an empty submission shows the previous
     * picture again, so it must neither clear a presentation deadline nor
     * count as presented. */
#ifndef HGSS_PROFILE_OFF
    if (s_queue_pending) {
        kj_perf_publish_end(f.game_frame);
    } else {
        kj_perf_publish_empty(f.game_frame);
    }
#else
    kj_perf_publish_end(f.game_frame);
#endif
    renderer_report_window(&f);
    renderer_run_test_directives(&f);
}
