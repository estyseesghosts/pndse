/*
 * kj_g3_internal.h: includes, build switches and the profile macros shared
 * by the parts of the DS geometry engine.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_INTERNAL_H
#define KJ_G3_INTERNAL_H

#include "../diagnostics/perf.h"
#include "kj_bytes.h"
#include "kj_field_view.h"
#include "kj_g3.h"
#include "kj_g3_cull.h"
#include "kj_g3_diag_internal.h"
#include "kj_g3_dl_internal.h"
#include "kj_g3_dl_trust.h"
#include "kj_g3_vertex_reuse.h"
#include "kj_g3_matrix.h"
#include "kj_lighting.h"

#include <nitro.h>
#include <nitro_port.h>
#include <nitro_port_gx3d.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The display-list cache is on by default: KJ_DL_VERIFY found 0 mismatches
 * in the intro, title, Goldenrod idle, and Goldenrod -> Route 34 -> trainer
 * battle -> field (2026-11-13). --define KJ_DL_NO_CACHE builds the
 * uncached decoder for A/B runs and bisects. */
#if !defined(KJ_DL_NO_CACHE) && !defined(KJ_DL_CACHE)
#define KJ_DL_CACHE
#endif
/* GPU lighting is the default fallback for lit lists that cannot stay baked.
 * Normal block hits clear key_misses, so alternating hits and misses do not
 * trigger the two-miss fallback. The reverted experiment removed that reset,
 * not GPU lighting. Define KJ_G3_CPU_LIGHTING for the CPU reference path. */
#ifndef KJ_G3_CPU_LIGHTING
#define KJ_G3_GPU_LIGHTING
#endif

extern unsigned char NitroPort_IoReg[];

/* The differential fixture is compiled against both this source and the
 * pre-split reference, where the sampled profile table had its own report
 * helper. Here the table is cleared by the single diagnostics reset; the
 * macro keeps that fixture source identical on both sides. */
#define dl_profile_report() kj_g3_diag_reset()

#ifndef HGSS_PROFILE_OFF
/* Work census: declared before the hot helpers that increment it. Compile-time
 * gated so a normal build has no branches or storage for it. */
static kj_g3_work s_work;
static bool s_coarse_sample;
static uint32_t s_sample_normals, s_sample_shade_misses;
static uint64_t s_coarse_layout;
static uint32_t s_dl_layout_checks, s_dl_layout_steps;
static uint32_t s_dl_layout_generic, s_dl_layout_rebuilds;
static uint32_t s_dl_key_logs;
#ifdef KJ_G3_REPLAY_DIAG
enum {
    REPLAY_STAGE_STATE,
    REPLAY_STAGE_VIS,
    REPLAY_STAGE_PALETTE,
    REPLAY_STAGE_TAIL,
    REPLAY_STAGE_COUNT
};
static uint64_t s_replay_state_ticks, s_replay_vis_ticks;
static uint64_t s_replay_palette_ticks, s_replay_tail_ticks;
/* Remainder buckets named by LOG220: the state snapshot's word compare and
 * its miss-path capture, and the per-event replay_exec dispatch loops. The
 * compare and capture are outside the rotating stages, so they are timed on
 * every sampled call (1/64 of FIFO calls, like copy). The dispatch loops
 * include the execute() calls the rotating selector credits to the state
 * stage, so they are timed only on sampled calls where that selector did not
 * pick the state stage; the buckets stay disjoint. */
static uint64_t s_replay_compare_ticks, s_replay_capture_ticks, s_replay_dispatch_ticks;
static uint32_t s_replay_stage_sel, s_replay_stage_samples[REPLAY_STAGE_COUNT];
static uint32_t s_replay_calls, s_replay_execs;
/* Tick reads are expensive on ARM11. Time one rotating stage per sampled
 * FIFO call so the total probe cost stays small relative to replay. */
#define replay_timed(stage, counter, call)                                                         \
    do {                                                                                           \
        const bool sampled = s_coarse_sample;                                                      \
        const bool timed = sampled && s_replay_stage_sel == (stage);                               \
        const u64 t = timed ? svcGetSystemTick() : 0;                                              \
        (call);                                                                                    \
        if (sampled) {                                                                             \
            ++s_replay_execs;                                                                      \
        }                                                                                          \
        if (timed) {                                                                               \
            (counter) += svcGetSystemTick() - t;                                                   \
        }                                                                                          \
    } while (0)
#endif
#endif
#ifndef KJ_G3_REPLAY_DIAG
#define replay_timed(stage, counter, call)                                                         \
    do {                                                                                           \
        (call);                                                                                    \
    } while (0)
#endif
#ifndef HGSS_PROFILE_OFF
#define replay_exec(op, p)                                                                         \
    do {                                                                                           \
        ++s_work.replay_ops;                                                                       \
        replay_timed(REPLAY_STAGE_STATE, s_replay_state_ticks, execute(op, p));                    \
    } while (0)
#else
#define replay_exec(op, p) replay_timed(REPLAY_STAGE_STATE, s_replay_state_ticks, execute(op, p))
#endif
#define replay_apply(st) replay_timed(REPLAY_STAGE_STATE, s_replay_state_ticks, dl_state_apply(st))

#endif
