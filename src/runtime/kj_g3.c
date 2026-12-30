/*
 * kj_g3.c: the DS geometry engine, DS side.
 *
 * Interprets the G3 command stream (direct opcode writes and packed GXFIFO
 * words) with the DS's semantics, and produces a kj_g3_frame per
 * SWAP_BUFFERS for the PICA backend.
 *
 * Division of work (kohjoh's docs/architecture/3d.md):
 *   CPU (here): matrix stacks and products (20.12 fixed, as the DS), the
 *     game-visible results (clip/vector matrix registers, BOX/POS/VEC
 *     tests, GXSTAT levels), per-vertex lighting and texture-coordinate
 *     generation (exact DS fixed point), primitive assembly to indexed
 *     triangles, material batching.
 *   GPU: position transform. Vertices stay in object space (s16 4.12) and
 *     carry an index into a small palette of clip matrices uploaded per
 *     draw, so no per-vertex matrix math or clipping runs on the ARM11.
 *
 * Fixed-point lighting and texgen follow GBATEK as verified by hgss-3ds
 * (3ds_port/nitro/src/port_gx3d.c @ a26c003, GPL-3.0): shade(),
 * transform_texcoords(), set_geo_position().
 *
 * This file holds the FIFO entry points, the display-list cache decision and
 * the diagnostics counters. The rest of the unit is in the parts below, one
 * include chain in definition order.
 */

#include "kj_g3.h"
#include "kj_g3_internal.h"
#include "kj_g3_pool_internal.h"
#include "kj_g3_stacks_internal.h"
#include "kj_g3_shading_internal.h"
#include "kj_g3_vertex_internal.h"
#include "kj_g3_tests_internal.h"
#include "kj_g3_exec_internal.h"
#include "kj_g3_decode_internal.h"
#include "kj_g3_box_internal.h"
#include "kj_g3_record_internal.h"
#include "kj_g3_key_internal.h"
#include "kj_g3_sample_internal.h"
#include "kj_g3_replay_internal.h"
#include "kj_g3_state_list_internal.h"
#include "kj_g3_plan_internal.h"

/* A field move hides the lit billboard and draws a flat OBJ instead.
 * Remember its actual vertex modulation before the substitution. Sample
 * only emitted geometry, never a previous NPC or an uncaptured frame. */
static const void *s_player_billboard;
static uint32_t s_player_rgb = 0xffffffu;

void NitroPort_PlayerBillboardDeleted(const void *object) {
    if (object == s_player_billboard) {
        s_player_billboard = NULL;
    }
}

void NitroPort_PlayerBillboard(const void *object) {
    s_player_billboard = object;
}

unsigned int NitroPort_PlayerDrawBegin(const void *object) {
    return object && object == s_player_billboard && s_capture_scene
               ? s_buf[s_build].frame.vert_count
               : UINT32_MAX;
}

void NitroPort_PlayerDrawEnd(unsigned int first) {
    const frame_buf *fb = &s_buf[s_build];
    if (!s_capture_scene || first >= fb->frame.vert_count) {
        return;
    }
    const kj_g3_vertex *v = &fb->verts[first];
    if (v->pad & 0x80u) {
        const unsigned light = fb->vert_light[first];
        if (light >= fb->frame.lighting_count) {
            return;
        }
        int32_t normal[3];
        uint32_t rgba;
        memcpy(&rgba, &v->r, sizeof(rgba));
        kj_lighting_unpack_normal(rgba, v->mtx, v->pad, normal);
        const uint16_t rgb = kj_lighting_color(normal, &fb->lighting[light]);
        s_player_rgb = EXPAND5[rgb & 31u] | (EXPAND5[(rgb >> 5) & 31u] << 8) |
                       (EXPAND5[(rgb >> 10) & 31u] << 16);
    } else {
        s_player_rgb = v->r | (v->g << 8) | (v->b << 16);
    }
}

uint32_t kj_g3_player_rgb(void) {
    return s_player_rgb;
}

static void fifo_words_impl(const uint32_t *words, size_t count) {
#ifndef HGSS_PROFILE_OFF
    ++s_fifo_calls;
#endif
#ifndef HGSS_PROFILE_OFF
    s_fifo_words += (u32)count;
    ++s_work.calls;
    s_work.words += (uint32_t)count;
#endif
    if (s_param_count[0x16] == 0) {
        build_param_table();
    }
#ifndef KJ_DL_CACHE
    /* KJ_DL_NO_CACHE: every list decoded live. */
    decode_words(words, count);
    return;
#endif
    if (count < DL_MIN_WORDS || count > 0xFFFFFu || s_in_begin || s_fifo_need > 0 || s_rec.active) {
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_SHORT] += (uint32_t)count;
        ++s_work.live_decodes;
#endif
        if (count < DL_MIN_WORDS) {
#ifndef HGSS_PROFILE_OFF
            s_dl_cov[DLC_SMALL] += (uint32_t)count;
#endif
        } else if (s_fifo_need > 0) {
#ifndef HGSS_PROFILE_OFF
            s_dl_cov[DLC_SPLIT] += (uint32_t)count;
#endif
        } else if (s_in_begin) {
#ifndef HGSS_PROFILE_OFF
            s_dl_cov[DLC_BEGIN] += (uint32_t)count;
#endif
            if ((words[0] & 0xFFu) == 0x40u) {
#ifndef HGSS_PROFILE_OFF
                s_dl_cov[DLC_BEGIN_FIRST] += (uint32_t)count;
#endif
            }
        }
        if (!s_in_begin && s_fifo_need == 0 && !s_rec.active && count != 0 &&
            (words[0] & 0xFFu) != 0 && (words[0] >> 8) == 0 &&
            s_param_count[words[0] & 0xFFu] == count - 1) {
            /* Single complete command (box tests, matrix ops): dispatch
             * directly, skipping the generic decode walk. Recording is
             * excluded above, so no rec_command hooks are bypassed, and
             * the counters above keep the census identical. */
            hot_command(words[0] & 0xFFu, words + 1);
            return;
        }
        decode_words(words, count);
        return;
    }
    /* count <= 0xFFFFF is established above, so the word-copy narrowing and
     * multiplication below are already bounded. */
    bool words_same = false;
    dl_entry *e = dl_slot(words, (uint32_t)count);
    if (e == NULL) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.live_decodes;
#endif
        decode_words(words, count);
        return;
    }
    if (e->ptr != words || e->count != count) {
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_NEW] += (uint32_t)count;
#endif
        dl_free(e);
        uint32_t *copy = dl_alloc((uint32_t)count * 4u);
        if (copy == NULL) {
            dl_flush_all();
            decode_words(words, count);
            return;
        }
        e->words = copy;
        e->ptr = words;
        e->count = (uint32_t)count;
        memcpy(e->words, words, count * 4u);
        dl_set_reads(e, words, count);
        if ((e->reads[0] & DL_HAS_VERTEX_DATA) == 0) {
            dl_layout_plan(e, words, count);
        } else {
            e->nlayout = 0;
        }
    }
#ifdef KJ_G3_GPU_LIGHTING
    else if (e->gpu_lit && !(e->gpu_churn && (s_stats.swaps & DL_NEVER_RECHECK_MASK) == 0u &&
                             e->last_frame != s_stats.swaps)) {
        vertex_plan(e, words, count);
        return;
    }
#endif
    else if (e->recorded && !e->never && (e->reads[0] & DL_HAS_VERTEX_DATA) == 0 &&
             dl_state_layout_same(e, words, count)) {
        e->last_frame = s_stats.swaps;
        dl_state_replay(e, words, count);
#ifndef HGSS_PROFILE_OFF
        ++s_dl_hits;
        ++s_work.state_hits;
        s_dl_cov[DLC_HIT] += (uint32_t)count;
#endif
        return;
    } else if (e->never && (s_stats.swaps & DL_NEVER_RECHECK_MASK) != 0u) {
        /* An unrecordable list decodes live whatever its content, so the
         * content check only matters for noticing it became recordable;
         * the title's lit Ho-Oh lists spent 6.8% of samples comparing */
        e->last_frame = s_stats.swaps;
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_NEVER] += (uint32_t)count;
#endif
#ifndef HGSS_PROFILE_OFF
        ++s_dl_uncacheable;
        ++s_work.never_decodes;
        s_sample_reject |= e->reject_mask;
#endif
        dl_decode_never(e, words, count);
        return;
    } else {
#ifndef HGSS_PROFILE_OFF
        if (e->never) {
            ++s_sample_rechecks;
        }
#endif
#ifdef KJ_G3_GPU_LIGHTING
        if (e->gpu_lit) {
            /* Churned GPU-lit list, 64-picture retry: bake again; one more
             * key miss returns it to the plan. */
            dl_drop_recording(e);
            e->gpu_lit = e->gpu_churn = false;
            e->key_misses = 1;
        }
#endif
        words_same = kj_g3_dl_content_same(e, words, (uint32_t)count);
        if (!words_same) {
#ifndef HGSS_PROFILE_OFF
            s_dl_cov[DLC_CHANGED] += (uint32_t)count;
#endif
            memcpy(e->words, words, count * 4u);
            dl_drop_recording(e);
            e->never = false;
            e->needs_light = false;
            e->key_misses = 0;
            dl_set_reads(e, words, count);
            if ((e->reads[0] & DL_HAS_VERTEX_DATA) == 0) {
                dl_layout_plan(e, words, count);
            } else {
                e->nlayout = 0;
            }
        }
    }
    e->last_frame = s_stats.swaps;
    if (e->never) {
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_NEVER] += (uint32_t)count;
#endif
#ifndef HGSS_PROFILE_OFF
        ++s_dl_uncacheable;
        ++s_work.never_decodes;
        s_sample_reject |= e->reject_mask;
#endif
        dl_decode_never(e, words, count);
        return;
    }
    const bool texgen = (s_tex_param >> 30) != 0;
    bool verify = false;
    const unsigned entry_lights = ((s_attr & 0xFu) != 0) | (((s_attr_pending & 0xFu) != 0) << 1);
    const uint32_t reads = e->reads[entry_lights];
#ifdef KJ_G3_GPU_LIGHTING
    /* Baked entries start from a literal colour: an inherited PICA-lit
     * colour resolves exactly here, so recording and replay both append
     * literal vertices to unlit batches. */
    if (s_color_gpu) {
        resolve_color();
        s_color_gpu = false;
        update_color_rgba();
    }
    const bool lit =
        e->needs_light || ((reads & DL_HAS_NORMAL) && ((s_attr | s_attr_pending) & 0xFu) != 0);
#else
    const bool lit = e->needs_light || ((s_attr | s_attr_pending) & 0xFu) != 0;
#endif
    const size_t key_bytes = dl_key_size(lit, texgen, reads);
    bool regen = false;
    const bool key_hit = e->recorded && e->lit == lit && e->texgen == texgen &&
                         dl_key_hit_regen(&e->key, lit, texgen, reads, e->texgen_baked, &regen);
    if (key_hit) {
        frame_buf *fb = &s_buf[s_build];
        if (fb->frame.vert_count + dl_vertex_bound(e) <= KJ_G3_MAX_VERTS &&
            fb->frame.index_count + e->nidx <= KJ_G3_MAX_INDICES &&
            fb->frame.batch_count + e->nblocks + 2 <= KJ_G3_MAX_BATCHES) {
#ifdef KJ_DL_VERIFY
            if (s_capture_scene) {
                verify = true;
            } else {
                dl_replay(e, words, regen);
                return;
            }
#else
            e->key_misses = 0;
            dl_replay(e, words, regen);
#ifndef HGSS_PROFILE_OFF
            ++s_dl_hits;
            ++s_work.block_hits;
            /* Large list replayed with unchanged words: counted here so the
             * hit never inflates the key-miss tally in the record path. */
            if (count >= 512u && words_same) {
                ++s_work.same_words_key_hit;
            }
#endif
#ifndef HGSS_PROFILE_OFF
            s_dl_cov[DLC_HIT] += (uint32_t)count;
#endif
            return;
#endif
        }
    }

    if (!s_capture_scene) {
        /* State/tests/counts still run; never record unwritten GPU vertices. */
#ifndef HGSS_PROFILE_OFF
        ++s_work.live_decodes;
        /* A true key miss outside scene capture still rebuilds geometry; a
         * capacity fallthrough from a hit does not count here. */
        if (count >= 512u && words_same && !key_hit) {
            ++s_work.same_words_key_miss;
        }
#endif
        decode_words(words, count);
        return;
    }
    /* Only a miss (or diagnostic live verification) needs an entry snapshot. */
    dl_key key;
    dl_make_key(&key, lit, texgen, reads);
#ifndef HGSS_PROFILE_OFF
    /* A large list whose bytes did not change but whose key missed is
     * geometry being rebuilt for a state dependency, not new content. */
    if (count >= 512u && words_same && !key_hit && !verify) {
        ++s_work.same_words_key_miss;
    }
    if (e->recorded && !verify && s_dl_key_logs < 32u &&
        kj_bytes_same(e->words, words, count * 4u)) {
        const uint32_t *a = (const uint32_t *)&key, *b = (const uint32_t *)&e->key;
        const unsigned words = (unsigned)(key_bytes / 4u);
        unsigned first = 0;
        while (first < words && a[first] == b[first]) {
            ++first;
        }
        NitroPort_Log(
            "[dlkey] list %08lx words %u lit %d texgen %d first %s(%u) %08lx vs %08lx misses %u",
            (unsigned long)(uintptr_t)e->ptr, (unsigned)count, lit, texgen, dl_key_field(first),
            first, first < words ? (unsigned long)a[first] : 0ul,
            first < words ? (unsigned long)b[first] : 0ul, (unsigned)e->key_misses);
        ++s_dl_key_logs;
    }
#endif
#ifdef KJ_DL_VERIFY
    if (e->recorded && !verify) {
        static uint32_t logged;
        if (logged < 30 && s_stats.swaps > 4600u) {
            ++logged;
            const uint32_t *a = (const uint32_t *)&key, *b = (const uint32_t *)&e->key;
            unsigned first = 0;
            while (first < key_bytes / 4 && a[first] == b[first]) {
                ++first;
            }
            NitroPort_Log("[dlmiss] list %p lit %d/%d texgen %d/%d key word %u: %08lx vs %08lx",
                          (const void *)words, lit, e->lit, texgen, e->texgen, first,
                          first < key_bytes / 4 ? (unsigned long)a[first] : 0ul,
                          first < key_bytes / 4 ? (unsigned long)b[first] : 0ul);
        }
    }
#endif
    /* record */
    if (verify) {
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_HIT] += (uint32_t)count;
#endif
    } else if (e->recorded) {
#ifndef HGSS_PROFILE_OFF
        s_dl_cov[DLC_KEY] += (uint32_t)count;
#endif
    }
#ifndef HGSS_PROFILE_OFF
    ++s_dl_misses;
#endif
    if (e->recorded && !verify) {
        dl_drop_recording(e);
#ifdef KJ_G3_GPU_LIGHTING
        if (lit && ++e->key_misses >= 2u) {
            /* The lighting key changes from call to call: rebaking would
             * light every vertex on the CPU each time. Light it on the PICA. */
            e->gpu_lit = e->gpu_churn = true;
            vertex_plan(e, words, count);
            return;
        }
#endif
    }
    frame_buf *fb = &s_buf[s_build];
    /* reset every scalar field (the arrays need no clearing; nevents and
     * nblocks follow them in the struct, so one memset cannot cover them) */
    s_rec.active = s_rec.bad = s_rec.has_matrix = s_rec.vecdep = false;
    s_rec.nevents = 0;
    s_rec.nblocks = 0;
    s_rec.nimports = 0;
    s_rec.block_import0 = 0;
    s_rec.ntexsrc = 0;
    s_rec.texgen_bad = false;
    s_rec.texgen_pending = false;
    s_rec.import_source_bad = false;
    s_rec.import_overflow = false;
    s_rec.entry_clipver = s_clip_version;
    s_rec.palette_need = rec_palette_need(words, count);
    s_rec.active = true;
    s_rec.base = words;
    s_rec.v0 = fb->frame.vert_count;
    s_rec.i0 = fb->frame.index_count;
    rec_open_block();
    const uint32_t drops0 =
        fb->frame.dropped_verts + fb->frame.dropped_batches + fb->frame.unsupported;
#ifndef HGSS_PROFILE_OFF
    uint32_t why_before[8];
    memcpy(why_before, s_dl_why, sizeof(why_before));
#endif
#ifdef KJ_G3_GPU_LIGHTING
    s_bake_lighting = true;
#endif
#ifndef HGSS_PROFILE_OFF
    /* Counted here, after the vertex-plan exit above, so each FIFO call has
     * exactly one terminal path in the census. */
    ++s_work.live_decodes;
#endif
    decode_words(words, count);
#ifdef KJ_G3_GPU_LIGHTING
    s_bake_lighting = false;
#endif
    rec_close_block();
    if (!s_rec.bad) {
        rec_finalize_runs();
    }
    s_rec.active = false;

    if (fb->frame.dropped_verts + fb->frame.dropped_batches + fb->frame.unsupported != drops0 ||
        s_fifo_need > 0) {
        s_rec.bad = true;
#ifndef HGSS_PROFILE_OFF
        ++s_dl_why[2];
#endif
    }
    if (s_rec.vecdep && s_rec.has_matrix) {
        s_rec.bad = true;
#ifndef HGSS_PROFILE_OFF
        ++s_dl_why[3];
#endif
    }
    if (s_rec.vecdep && !lit && !s_rec.bad) {
        /* keyed without the lighting state it turned out to read: key on it
         * from now on and record next time */
        e->needs_light = true;
        return;
    }
#ifdef KJ_DL_VERIFY
    if (verify) {
        dl_verify(e, fb, regen);
        return;
    }
#endif
    if (s_rec.bad) {
#ifdef KJ_G3_GPU_LIGHTING
        if (reads & DL_HAS_NORMAL) {
            /* Lit under its own matrix changes, or shared strip vertices:
             * keep the live plan with PICA lighting. */
            e->gpu_lit = true;
            e->gpu_churn = false;
            return;
        }
#endif
        e->never = true;
#ifndef HGSS_PROFILE_OFF
        e->reject_mask = 0;
        for (unsigned i = 0; i < 8; ++i) {
            if (s_dl_why[i] != why_before[i]) {
                e->reject_mask |= 1u << i;
            }
        }
        s_sample_reject |= e->reject_mask;
#endif
        dl_compile_commands(e);
        return;
    }
    /* Establish the underflow and multiplication bounds before computing the
     * differences: a wrapped value must never feed a reserve size. */
    if (fb->frame.vert_count < s_rec.v0 || fb->frame.index_count < s_rec.i0 ||
        fb->frame.vert_count - s_rec.v0 > UINT32_MAX / (uint32_t)sizeof(kj_g3_vertex) ||
        fb->frame.index_count - s_rec.i0 > UINT32_MAX / 2u) {
        dl_flush_all();
        return;
    }
    const uint32_t nv = fb->frame.vert_count - s_rec.v0, ni = fb->frame.index_count - s_rec.i0;
    if (!dl_reserve((void **)&e->events, &e->cap_events, s_rec.nevents + 1u, 4u) ||
        !dl_reserve((void **)&e->blocks, &e->cap_blocks, s_rec.nblocks + 1u,
                    (uint32_t)sizeof(dl_block)) ||
        !dl_reserve((void **)&e->imports, &e->cap_imports, s_rec.nimports,
                    (uint32_t)sizeof(dl_import)) ||
        !dl_reserve((void **)&e->verts, &e->cap_verts, nv, (uint32_t)sizeof(kj_g3_vertex)) ||
        !dl_reserve((void **)&e->idx, &e->cap_idx, ni, 2u)) {
        dl_flush_all(); /* arena full: start over (re-recorded on later calls) */
        return;
    }
    /* Texgen entries keep per-vertex texgen sources so replay can
     * regenerate texcoords under a changed texture matrix. Only when
     * every recorded vertex captured a source; otherwise the entry
     * keeps the ordinary rebake-on-matrix-change behavior. Imported
     * copies never captured one, so they keep the same rebake path. */
    e->texgen_baked = false;
    if (texgen && nv != 0 && !s_rec.texgen_bad && s_rec.ntexsrc == nv && s_rec.nimports == 0u &&
        dl_reserve((void **)&e->texsrc, &e->cap_texsrc, nv, (uint32_t)sizeof(*e->texsrc))) {
        memcpy(e->texsrc, s_rec.texsrc, nv * sizeof(*e->texsrc));
        e->texgen_baked = true;
    }
    memcpy(e->events, s_rec.events, s_rec.nevents * 4u);
    memcpy(e->blocks, s_rec.blocks, s_rec.nblocks * sizeof(dl_block));
    if (s_rec.nimports != 0u) {
        memcpy(e->imports, s_rec.imports, s_rec.nimports * sizeof(dl_import));
    }
    e->nevents = s_rec.nevents;
    e->nblocks = s_rec.nblocks;
    e->nimports = s_rec.nimports;
    e->fixed_clip = !s_rec.has_matrix;
    for (unsigned c = 0; c < 3; ++c) {
        e->lo[c] = INT16_MAX;
        e->hi[c] = INT16_MIN;
        for (uint32_t b = 0; b < s_rec.nblocks; ++b) {
            if (s_rec.blocks[b].lo[c] < e->lo[c]) {
                e->lo[c] = s_rec.blocks[b].lo[c];
            }
            if (s_rec.blocks[b].hi[c] > e->hi[c]) {
                e->hi[c] = s_rec.blocks[b].hi[c];
            }
        }
    }
    if (nv) {
        memcpy(e->verts, &fb->verts[s_rec.v0], nv * sizeof(kj_g3_vertex));
    }
    for (uint32_t b = 0; b < s_rec.nblocks; ++b) {
        const dl_block *bl = &s_rec.blocks[b];
        for (uint32_t i = 0; i < bl->nidx; ++i) {
            const uint32_t abs = fb->indices[s_rec.i0 + bl->first_idx + i];
            e->idx[bl->first_idx + i] = (uint16_t)(abs - (s_rec.v0 + bl->first_vert));
        }
    }
    e->nverts = nv;
    e->nidx = ni;
    e->recording = ++s_dl_recordings;

    memcpy(&e->key, &key, key_bytes);
    e->lit = lit;
    e->texgen = texgen;
    dl_capture_exit(&e->exit, s_rec.v0);
    if (e->exit.in_begin) {
        /* An open primitive whose vertices cannot be rebased from the last
         * block is unrecordable; replay's own last_block_rel handles the
         * valid case. */
        if (!e->exit.prim_valid || !rec_open_prim_rebasable(&e->exit)) {
#ifndef HGSS_PROFILE_OFF
            ++s_dl_why[5];
            e->reject_mask = 1u << 5;
            s_sample_reject |= e->reject_mask;
#endif
            dl_drop_recording(e);
#ifdef KJ_G3_GPU_LIGHTING
            if (reads & DL_HAS_NORMAL) {
                e->gpu_lit = true;
                e->gpu_churn = false;
                return;
            }
#endif
            e->never = true;
            return;
        }
    }
    e->recorded = true;
}

void NitroPort_GxFifoWords(const uint32_t *words, size_t count) {
    settle_before_words(words, count);
#ifndef HGSS_PROFILE_OFF
    s_capture_frame_fifo += (uint32_t)count;
    const bool outer = s_coarse_depth++ == 0;
    u64 start = 0;
    u64 capture_start = 0;
    u64 decode = 0, replay = 0, copy = 0;
    if (outer) {
        /* Deterministic PRNG avoids locking the stride to a model's calls. */
        s_coarse_seq ^= s_coarse_seq << 13;
        s_coarse_seq ^= s_coarse_seq >> 17;
        s_coarse_seq ^= s_coarse_seq << 5;
        s_coarse_sample = (s_coarse_seq & 63u) == 0;
        if (s_coarse_sample) {
            ++s_coarse_n;
#ifdef KJ_G3_REPLAY_DIAG
            s_replay_stage_sel = (uint32_t)((s_coarse_seq >> 6) % REPLAY_STAGE_COUNT);
            ++s_replay_stage_samples[s_replay_stage_sel];
#endif
            s_sample_normals = s_sample_shade_misses = 0;
            s_sample_reject = s_sample_rechecks = 0;
            s_sample_copy_bytes = 0;
            decode = s_coarse_decode;
            replay = s_coarse_replay;
            copy = s_coarse_copy;
            start = svcGetSystemTick();
        }
    }
    /* CAPTURE is the logic-phase subset of LOGIC: time the whole call only
     * while a scene is being produced (s_capture_scene). Publish-phase
     * replay is excluded; it is already inside the G3D stage. Outermost
     * only, so nested FIFO submissions are counted once. Sampled on 1/16
     * of frames (hot-path Defect 3): at ~552 FIFO calls per hardware frame
     * the tick pair per outermost call was itself a measurable stage cost
     * in prof builds; other stages keep per-frame timing. */
    if (outer && s_capture_scene && kj_perf_capture_sampled()) {
        capture_start = kj_perf_now();
    }
#endif
    fifo_words_impl(words, count);
#ifndef HGSS_PROFILE_OFF
    if (capture_start != 0) {
        kj_perf_add(KJ_PERF_CAPTURE, kj_perf_now() - capture_start);
    }
    if (outer && s_coarse_sample) {
        const u64 elapsed = svcGetSystemTick() - start;
        s_coarse_total += elapsed;
        dl_profile_add(words, count, (uintptr_t)__builtin_return_address(0), elapsed,
                       s_coarse_decode - decode, s_coarse_replay - replay, s_coarse_copy - copy);
    }
    --s_coarse_depth;
    if (outer) {
        s_coarse_sample = false;
    }
#endif
}

/* Collect and reset are separate operations so the reporting boundary can
 * capture the whole window first, zero it exactly once, and only then format
 * the immutable snapshot. Neither function logs. */
void kj_g3_diag_capture(kj_g3_diag *out) {
    memset(out, 0, sizeof(*out));
    out->dl_hits = s_dl_hits;
    out->dl_misses = s_dl_misses;
    out->dl_uncacheable = s_dl_uncacheable;
    out->dl_bytes = kj_g3_dl_store_used(); /* occupancy, not cumulative */
    out->flushes = kj_g3_dl_store_flushes();
#ifndef HGSS_PROFILE_OFF
    out->sample_n = s_coarse_n;
    out->sample_total = s_coarse_total;
    out->sample_decode = s_coarse_decode;
    out->sample_replay = s_coarse_replay;
    out->sample_copy = s_coarse_copy;
    out->sample_layout = s_coarse_layout;
#ifdef KJ_G3_REPLAY_DIAG
    out->sample_state_ticks = s_replay_state_ticks;
    out->sample_vis_ticks = s_replay_vis_ticks;
    out->sample_palette_ticks = s_replay_palette_ticks;
    out->sample_tail_ticks = s_replay_tail_ticks;
    out->sample_compare_ticks = s_replay_compare_ticks;
    out->sample_capture_ticks = s_replay_capture_ticks;
    out->sample_dispatch_ticks = s_replay_dispatch_ticks;
    memcpy(out->sample_stage_counts, s_replay_stage_samples, sizeof(out->sample_stage_counts));
    out->sample_replay_calls = s_replay_calls;
    out->sample_replay_execs = s_replay_execs;
#endif
    dl_profile_top(out->profile_top, &out->profile_top_count);
    out->profile_overflow = s_dl_profile_overflow;
    out->profile_omitted_ticks = s_dl_profile_omitted_ticks;
    out->layout_checks = s_dl_layout_checks;
    out->layout_steps = s_dl_layout_steps;
    out->layout_generic = s_dl_layout_generic;
    out->layout_rebuilds = s_dl_layout_rebuilds;
    out->key_logs = s_dl_key_logs;
    out->plan_calls = s_dl_plan_calls;
    out->plan_words = s_dl_plan_words;
    out->work = s_work;
#ifdef KJ_G3_CULL
    out->cull_tests = s_cull_tests;
    out->cull_blocks = s_cull_blocks;
    out->cull_verts = s_cull_verts;
    out->cull_tris = s_cull_tris;
#endif
    out->skipped_producers = s_skipped_producers;
    out->skipped_producer_fifo = s_skipped_producer_fifo;
    out->captured_scenes = s_captured_scenes;
    out->discarded_scenes = s_discarded_scenes;
    out->discarded_vertices = s_discarded_vertices;
    out->discarded_indices = s_discarded_indices;
#endif
    memcpy(out->why, s_dl_why, sizeof(out->why));
    memcpy(out->cov, s_dl_cov, sizeof(out->cov));
}

void kj_g3_diag_reset(void) {
#ifndef HGSS_PROFILE_OFF
    s_coarse_n = 0;
    s_coarse_total = s_coarse_decode = s_coarse_replay = s_coarse_copy = s_coarse_layout = 0;
#ifdef KJ_G3_REPLAY_DIAG
    s_replay_state_ticks = s_replay_vis_ticks = 0;
    s_replay_palette_ticks = s_replay_tail_ticks = 0;
    s_replay_compare_ticks = s_replay_capture_ticks = s_replay_dispatch_ticks = 0;
    memset(s_replay_stage_samples, 0, sizeof(s_replay_stage_samples));
    s_replay_calls = s_replay_execs = 0;
#endif
    memset(s_dl_profile, 0, sizeof(s_dl_profile));
    s_dl_profile_overflow = 0;
    s_dl_profile_omitted_ticks = 0;
    s_dl_layout_checks = s_dl_layout_steps = 0;
    s_dl_layout_generic = s_dl_layout_rebuilds = 0;
    s_dl_key_logs = 0;
    s_dl_plan_calls = s_dl_plan_words = 0;
    memset(&s_work, 0, sizeof(s_work));
#ifdef KJ_G3_CULL
    s_cull_tests = s_cull_blocks = s_cull_verts = s_cull_tris = 0;
#endif
    s_captured_scenes = s_discarded_scenes = 0;
    s_skipped_producers = 0;
    s_skipped_producer_fifo = 0;
    s_discarded_vertices = s_discarded_indices = 0;
#endif
    memset(s_dl_cov, 0, sizeof(s_dl_cov));
    memset(s_dl_why, 0, sizeof(s_dl_why));
    s_dl_hits = s_dl_misses = s_dl_uncacheable = 0;
    kj_g3_dl_store_reset_flushes();
}

#ifndef HGSS_PROFILE_OFF
void kj_g3_diag_note_window(uint32_t game_frames, uint32_t pictures) {
    s_work.game_frames = game_frames;
    s_work.pictures = pictures;
}
#endif

void kj_g3_take_profile(uint32_t *fifo_calls, uint32_t *fifo_words, uint32_t *direct_words,
                        uint32_t *verts) {
    *fifo_calls = s_fifo_calls;
    s_fifo_calls = 0;
    *fifo_words = s_fifo_words;
    *direct_words = s_direct_words;
    *verts = s_stats.commands;
    s_fifo_words = s_direct_words = 0;
    s_stats.commands = 0;
}
