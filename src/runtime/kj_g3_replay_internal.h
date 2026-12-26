/*
 * kj_g3_replay_internal.h: block append, culling and recorded display-list replay.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_REPLAY_INTERNAL_H
#define KJ_G3_REPLAY_INTERNAL_H

#include "kj_g3_key_internal.h"
#include "kj_g3_slice_internal.h"
#include "kj_g3_sample_internal.h"

static uint32_t dl_vertex_bound(const dl_entry *e) {
    return e->nverts;
}

/* `regen`: the caller rewrites the texture coordinates afterwards, so the
 * vertices are not the recorded ones and cannot be kept for a later picture. */
static bool dl_append_block(const dl_entry *e, const dl_block *b, bool regen,
                            uint32_t *v_first_out) {
#ifndef HGSS_PROFILE_OFF
    ++s_work.slice_calls;
#endif
    frame_buf *fb = &s_buf[s_build];
    uint32_t gid;
#ifdef KJ_G3_REPLAY_DIAG
    const bool palette_timed = s_coarse_sample && s_replay_stage_sel == REPLAY_STAGE_PALETTE;
    const u64 palette_start = palette_timed ? svcGetSystemTick() : 0;
#endif

    if (!current_gmtx(&gid)) {
        return false;
    }
    if (!batch_matches_state() && !open_batch()) {
        return false;
    }
    int slot = cached_slot(gid);
    if (slot < 0) {
        close_batch();
        if (!open_batch()) {
            return false;
        }
        slot = cached_slot(gid);
        if (slot < 0) {
            return false;
        }
    }
#ifdef KJ_G3_REPLAY_DIAG
    if (palette_timed) {
        s_replay_palette_ticks += svcGetSystemTick() - palette_start;
    }
#endif
#ifndef HGSS_PROFILE_OFF
    const u64 copy_start = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
    uint32_t v0 = fb->frame.vert_count;
    const uint32_t hi = (uint32_t)slot << 16;
    bool present = false;
#ifndef KJ_G3_NO_VERTEX_REUSE
    if (s_capture_scene && !regen) {
        const kj_g3_reuse_tag tag = {e->recording, (uint32_t)(b - e->blocks), (uint32_t)slot};

        v0 = kj_g3_vertex_reuse_place(&tag, v0, dl_vertex_bound(e), &present);
    }
#else
    (void)regen;
#endif
    /* The counts are locals because the SDK's -fno-strict-aliasing makes
     * every store below a possible write to *b: the compiler would reload
     * them for each vertex and index. */
    const uint32_t nverts = b->nverts, nidx = b->nidx;
    const uint32_t i0 = fb->frame.index_count;
    /* Reuse placement still runs on a hit so the reuse buffer sees the same
     * records as the live path; only the vertex and index loops are skipped. */
    uint32_t reads = 0;
    const size_t key_bytes = slice_key_bytes(e, &reads);
    kj_g3_slice *const sc =
        &s_slices[slice_slot_index(e->words, (uint32_t)(b - e->blocks), e->recording, v0, i0)];
    bool cached = false;

    if (nverts > KJ_G3_SLICE_MAX_VERTS || nidx > KJ_G3_SLICE_MAX_INDICES) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_miss_overflow;
#endif
    } else if (!sc->has_slice || sc->words != e->words) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_miss_slot;
#endif
    } else if ((bool)sc->capture_scene != s_capture_scene) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_miss_scene;
#endif
    } else if (!slice_key_same(sc, e, (uint32_t)(b - e->blocks), gid, (uint32_t)slot, reads,
                               key_bytes, present) ||
               sc->nverts != nverts || sc->nidx != nidx) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_miss_key;
#endif
    } else if (sc->v0 != v0 || sc->index_count != i0) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_miss_v0;
#endif
    } else {
        cached = true;
    }

    if (cached) {
        if (s_capture_scene && !present) {
            memcpy(&fb->verts[v0], sc->verts, nverts * sizeof(kj_g3_vertex));
        }
        memcpy(&fb->indices[i0], sc->indices, nidx * sizeof(uint16_t));
        if (e->exit.in_begin) {
            uint16_t *gmtx = &fb->vert_gmtx[v0];
            for (uint16_t *const gmtx_end = gmtx + nverts; gmtx != gmtx_end; ++gmtx) {
                *gmtx = (uint16_t)gid;
            }
        }
        fb->frame.vert_count = v0 + nverts;
        fb->frame.index_count = i0 + nidx;
        s_batch->index_count += nidx;
        *v_first_out = v0;
#ifndef HGSS_PROFILE_OFF
        ++s_work.slice_hits;
        s_work.slice_bytes_saved +=
            (s_capture_scene && !present ? (uint64_t)nverts * sizeof(kj_g3_vertex) : 0) +
            (uint64_t)nidx * 2u;
        if (s_coarse_sample) {
            s_coarse_copy += svcGetSystemTick() - copy_start;
            s_sample_copy_bytes +=
                (s_capture_scene && !present ? (uint64_t)b->nverts * sizeof(kj_g3_vertex) : 0) +
                b->nidx * 2u;
        }
#endif
        return true;
    }

    if (s_capture_scene && !present) {
        const uint32_t *src = (const uint32_t *)(e->verts + b->first_vert);
        const uint32_t *const src_end = src + nverts * 4u;
        uint32_t *dst = (uint32_t *)&fb->verts[v0];
        for (; src != src_end; src += 4, dst += 4) {
            const uint32_t xy = src[0], z = src[1], rgba = src[2], st = src[3];
            dst[0] = xy;
            dst[1] = (z & 0xFFFFu) | hi;
            dst[2] = rgba;
            dst[3] = st;
        }
    }
    /* Only an open primitive's vertices are looked up again (local_vertex). */
    if (e->exit.in_begin) {
        uint16_t *gmtx = &fb->vert_gmtx[v0];
        for (uint16_t *const gmtx_end = gmtx + nverts; gmtx != gmtx_end; ++gmtx) {
            *gmtx = (uint16_t)gid;
        }
    }
    const uint16_t *si = e->idx + b->first_idx;
    const uint16_t *const si_end = si + nidx;
    uint16_t *ix = fb->indices + fb->frame.index_count;
    while (si != si_end) {
        *ix++ = (uint16_t)(*si++ + v0);
    }
    fb->frame.vert_count = v0 + nverts;
    fb->frame.index_count += nidx;
    s_batch->index_count += nidx;
    *v_first_out = v0;
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_copy += svcGetSystemTick() - copy_start;
        s_sample_copy_bytes +=
            (s_capture_scene && !present ? (uint64_t)b->nverts * sizeof(kj_g3_vertex) : 0) +
            b->nidx * 2u;
    }
#endif
    /* Populate from the frame buffer, not from the source arrays: the cached
     * bytes are then exactly what the loop wrote, so the two paths cannot
     * drift. */
    if (nverts <= KJ_G3_SLICE_MAX_VERTS && nidx <= KJ_G3_SLICE_MAX_INDICES) {
        slice_record(sc, e, fb, v0, i0, gid, (uint32_t)slot, reads, key_bytes, nverts, nidx, true,
                     present, (uint32_t)(b - e->blocks));
    }
    return true;
}

/* Append one block of a run: the run already opened a matching batch with
 * palette room, and its blocks are never moved by vertex reuse, so every
 * relative index inside the run preserves its recorded offset. Imported
 * vertices resolve their slots from the materialised source vertex's batch
 * matrix value. */
static bool dl_append_run_block(const dl_entry *e, const dl_block *b, uint32_t run_vert_base,
                                uint32_t run_entry_vert0, uint32_t run_batch_base,
                                uint32_t *v_first_out) {
#ifndef HGSS_PROFILE_OFF
    ++s_work.slice_calls;
    ++s_work.run_appends;
#endif
    frame_buf *fb = &s_buf[s_build];
    uint32_t gid;

    if (!current_gmtx(&gid) || !batch_matches_state()) {
        return false;
    }
    const int slot = cached_slot(gid);
    if (slot < 0) {
        return false;
    }
    const uint32_t v0 = fb->frame.vert_count;
    const uint32_t nverts = b->nverts, nidx = b->nidx;
    const uint32_t imp_end = (uint32_t)b->first_import + b->nimports;
    uint32_t prev_dest = 0;
    bool have_prev = false;

    for (uint32_t ii = b->first_import; ii < imp_end; ++ii) {
        const dl_import *imp = &e->imports[ii];
        if (imp->dest_vert >= nverts || (have_prev && imp->dest_vert <= prev_dest) ||
            imp->source_vert < run_entry_vert0 || imp->source_seg >= b->batch_seq) {
            return false;
        }
        prev_dest = imp->dest_vert;
        have_prev = true;
        const uint32_t src_rel = (uint32_t)imp->source_vert - run_entry_vert0;
        if (src_rel > KJ_G3_MAX_VERTS) {
            return false;
        }
        const uint32_t src_idx = run_vert_base + src_rel;
        if (src_idx < run_vert_base || src_idx >= v0) {
            return false;
        }
        if (s_capture_scene) {
            const uint32_t sb_idx = run_batch_base + imp->source_seg;
            if (sb_idx >= fb->frame.batch_count) {
                return false;
            }
            const kj_g3_batch *sb = &fb->batches[sb_idx];
            const uint32_t src_slot = fb->verts[src_idx].mtx;
            if (sb->first_matrix == 0xFFFF || src_slot >= sb->matrix_count ||
                (uint32_t)sb->first_matrix + src_slot >= fb->frame.matrix_count) {
                return false;
            }
        }
    }
    /* Readiness only: compare the same key tuple the single-block cache uses,
     * without taking a hit or altering any run-block write. The metadata lets
     * the next picture report v0/index_count stability for this entry. */
#ifndef HGSS_PROFILE_OFF
    uint32_t reads = 0;
    size_t key_bytes = 0;
    uint32_t run_i0 = 0;
    kj_g3_slice *sc = NULL;
    if (b->nimports == 0 && nverts <= KJ_G3_SLICE_MAX_VERTS && nidx <= KJ_G3_SLICE_MAX_INDICES) {
        run_i0 = fb->frame.index_count;
        key_bytes = slice_key_bytes(e, &reads);
        sc = &s_slices[slice_slot_index(e->words, (uint32_t)(b - e->blocks), e->recording, v0,
                                        run_i0)];
        if (sc->known && slice_key_same(sc, e, (uint32_t)(b - e->blocks), gid, (uint32_t)slot,
                                        reads, key_bytes, false)) {
            if (sc->v0 == v0 && sc->index_count == run_i0) {
                ++s_work.run_ready;
            } else {
                ++s_work.run_miss_v0;
            }
        }
    }
#endif
    if (s_capture_scene || e->exit.in_begin) {
        uint32_t ii = b->first_import;
        for (uint32_t off = 0; off < nverts; ++off) {
            uint32_t v_slot = (uint32_t)slot;
            uint16_t imp_gmtx = (uint16_t)gid;
            bool is_import = false;
            if (ii < imp_end && e->imports[ii].dest_vert == off) {
                const dl_import *imp = &e->imports[ii++];
                const uint32_t src_rel = (uint32_t)imp->source_vert - run_entry_vert0;
                const uint32_t src_idx = run_vert_base + src_rel;
                if (s_capture_scene) {
                    const uint32_t sb_idx = run_batch_base + imp->source_seg;
                    const kj_g3_batch *sb = &fb->batches[sb_idx];
                    const uint32_t src_slot = fb->verts[src_idx].mtx;
                    const kj_g3_matrix *m = &fb->matrices[sb->first_matrix + src_slot];
                    const int islot = palette_slot_matrix(m);
                    if (islot < 0) {
                        return false;
                    }
                    v_slot = (uint32_t)islot;
                }
                imp_gmtx = fb->vert_gmtx[src_idx];
                is_import = true;
            }
            if (s_capture_scene) {
                const uint32_t *s = (const uint32_t *)(e->verts + b->first_vert + off);
                uint32_t *d = (uint32_t *)&fb->verts[v0 + off];
                d[0] = s[0];
                d[1] = (s[1] & 0xFFFFu) | (v_slot << 16);
                d[2] = s[2];
                d[3] = s[3];
            }
            if (e->exit.in_begin) {
                fb->vert_gmtx[v0 + off] = is_import ? imp_gmtx : (uint16_t)gid;
            }
        }
        if (ii != imp_end) {
            return false;
        }
    }
    const uint16_t *si = e->idx + b->first_idx;
    const uint16_t *const si_end = si + nidx;
    uint16_t *ix = fb->indices + fb->frame.index_count;
    while (si != si_end) {
        *ix++ = (uint16_t)(*si++ + v0);
    }
    fb->frame.vert_count = v0 + nverts;
    fb->frame.index_count += nidx;
    s_batch->index_count += nidx;
    *v_first_out = v0;
#ifndef HGSS_PROFILE_OFF
    if (sc != NULL && !sc->has_slice) {
        slice_record(sc, e, fb, v0, run_i0, gid, (uint32_t)slot, reads, key_bytes, nverts, nidx,
                     false, false, (uint32_t)(b - e->blocks));
    }
#endif
    return true;
}

#if !defined(KJ_G3_NO_CULL)
#define KJ_G3_CULL
#endif

#ifdef KJ_G3_CULL
#ifndef HGSS_PROFILE_OFF
static uint32_t s_cull_tests, s_cull_blocks, s_cull_verts, s_cull_tris;
#endif

/* Side planes of the picture under the current clip matrix, as object-
 * space plane vectors. The DS rejects polygons wholly outside the view in
 * its geometry engine before they reach polygon RAM; replaying them here
 * would copy their vertices and send them through the PICA's vertex
 * shaders only to be clipped. Planes: |x| <= 1.3125 w (the widescreen
 * 1.25 extension, always, conservatively, plus 1/16) and |y| <= 1.0625 w:
 * 16 x + 21 w >= 0 etc. In DS row-vector form clip_j = sum_i v_i m[i][j],
 * so plane p has coefficients a_i = s * 16 m[i][x|y] + k * m[i][w].
 * Near/far are not used: W-buffered scenes do not clip z.
 * Coffeepot 3d-scene-optimisation.md: cull per object or mesh, never per
 * triangle; the Goldenrod census found 72 of 124 batches wholly outside one
 * plane. Box/position/vector tests and every state command still execute,
 * so the game sees nothing different. */
static uint32_t s_plane_version, s_plane_view_gen;
static kj_g3_plane s_planes[4];
static kj_g3_mtx s_planes_src;
static bool s_planes_have_src = false;

static void cull_planes(void) {
    const kj_field_view_desc *v = kj_field_view_current();
    if (s_plane_version == s_clip_version && s_plane_view_gen == v->view_generation) {
        return;
    }
    /* Task 7 C: the coefficients come from the effective view, plus a
     * deliberate 1/16 guard margin. Legacy reproduces 21/16 and 17/16
     * exactly; 1x widens to 26/16 and 21/16, 2x tightens to 14/16 and 11/16
     * while still keeping geometry that intersects a screen edge. */
    const float fx = v->clip_hx * 16.0f, fy = v->clip_hy * 16.0f;
    int kx = (int)fx + ((float)(int)fx < fx ? 1 : 0) + 1;
    int ky = (int)fy + ((float)(int)fy < fy ? 1 : 0) + 1;
    if (kx < 16) {
        kx = 16;
    }
    if (ky < 16) {
        ky = 16;
    }
    const kj_g3_mtx *c = clip_matrix();
    /* A clip_version bump can leave the clip content unchanged; keep the
     * prepared planes when the source matrix is identical. */
    if (s_planes_have_src && s_plane_view_gen == v->view_generation &&
        memcmp(c, &s_planes_src, sizeof(s_planes_src)) == 0) {
        s_plane_version = s_clip_version;
        return;
    }
    int64_t exact[4][4];
    for (unsigned i = 0; i < 4; ++i) {
        const int64_t x = (int64_t)c->m[i][0] * 16, y = (int64_t)c->m[i][1] * 16;
        const int64_t wx = (int64_t)c->m[i][3] * kx, wy = (int64_t)c->m[i][3] * ky;
        exact[0][i] = wx + x;
        exact[1][i] = wx - x;
        exact[2][i] = wy + y;
        exact[3][i] = wy - y;
    }
    for (unsigned p = 0; p < 4; ++p) {
        kj_g3_plane_prepare(&s_planes[p], exact[p]);
    }
    s_planes_src = *c;
    s_planes_have_src = true;
    s_plane_version = s_clip_version;
    s_plane_view_gen = v->view_generation;
}

static int box_visibility(const int16_t lo[3], const int16_t hi[3]) {
    /* Task 7 D: A/B switch for the visibility optimisation alone. Face
     * culling in the GPU path is unaffected by this switch. */
    if (!kj_field_view_vis_cull_enabled()) {
        return 0;
    }
    cull_planes();
#ifndef HGSS_PROFILE_OFF
    ++s_cull_tests;
#endif
    return kj_g3_planes_classify(s_planes, lo, hi);
}

#if defined(KJ_G3_REPLAY_DIAG) && defined(KJ_G3_CULL)
static int replay_visibility(const int16_t lo[3], const int16_t hi[3]) {
    const bool timed = s_coarse_sample && s_replay_stage_sel == REPLAY_STAGE_VIS;
    const u64 t = timed ? svcGetSystemTick() : 0;
    const int vis = box_visibility(lo, hi);
    if (timed) {
        s_replay_vis_ticks += svcGetSystemTick() - t;
    }
    return vis;
}
#elif defined(KJ_G3_CULL)
#define replay_visibility box_visibility
#endif
#endif

/* Regenerate a baked block's texcoords under the current texture matrix:
 * baked vertices carry record-time texcoords, which go stale when only the
 * matrix changed. Sources and the raw texcoord in effect at record time were
 * captured per vertex, so regeneration is exact. */
static void dl_regen_block(const dl_entry *e, const dl_block *b, uint32_t v0) {
    uint32_t *w = (uint32_t *)&s_buf[s_build].verts[v0];

    for (uint32_t i = 0; i < b->nverts; ++i) {
        const int32_t *src = e->texsrc[b->first_vert + i];

        if (src[5] == 0) {
            w[i * 4u + 3u] = (uint16_t)src[0] | ((uint32_t)(uint16_t)src[1] << 16);
        } else if (src[5] == 1) {
            texgen(src, 1);
            w[i * 4u + 3u] = (uint16_t)s_texcoord[0] | ((uint32_t)(uint16_t)s_texcoord[1] << 16);
        } else {
            /* Modes 2/3 bake texcoord from the source plus the raw texcoord
             * in effect at record time; replay must use that stored raw. */
            int32_t tc[2];

            for (unsigned j = 0; j < 2; ++j) {
                const int64_t v = (int64_t)src[0] * s_tex.m[0][j] +
                                  (int64_t)src[1] * s_tex.m[1][j] + (int64_t)src[2] * s_tex.m[2][j];

                tc[j] = saturate16((v >> 20) + src[3 + j]);
            }
            w[i * 4u + 3u] = (uint16_t)tc[0] | ((uint32_t)(uint16_t)tc[1] << 16);
        }
    }
}

#ifdef KJ_G3_CULL
/* A run is kept or culled as a whole. Fixed-clip lists share one matrix, so
 * every block can be tested before the run starts; other runs need matrices
 * that their later state events have not restored yet and are never culled
 * one block at a time. */
static bool dl_run_culled(const dl_entry *e, const dl_block *first, int list_vis) {
    const uint32_t b0 = (uint32_t)(first - e->blocks);
    const uint32_t count = first->run_blocks;

    if (list_vis == 1) {
        return false;
    }
    if (e->exit.in_begin && b0 + count == e->nblocks) {
        return false;
    }
    if (!e->fixed_clip) {
        return false;
    }
    if (list_vis < 0) {
        return true;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (replay_visibility(e->blocks[b0 + i].lo, e->blocks[b0 + i].hi) >= 0) {
            return false;
        }
    }
    return true;
}
#endif

/* Make room for a whole run before its first block: frame vertex, index and
 * matrix lists, and per-segment batches with palette room for each segment's
 * own matrices plus its imported matrices. Returns true when the run must be
 * dropped. */
static bool dl_run_drop(const dl_entry *e, const dl_block *first, uint32_t verts, uint32_t nidx) {
    frame_buf *fb = &s_buf[s_build];
    const uint32_t run_batches = first->run_batches != 0u ? first->run_batches : 1u;
    const uint32_t total = first->run_palette != 0u ? first->run_palette : first->run_matrices;
    const uint32_t first_need =
        first->segment_need != 0u ? first->segment_need : first->run_matrices;
    const uint32_t max_cap = s_color_gpu ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE;
    const uint32_t b0 = (uint32_t)(first - e->blocks);

    if (b0 >= e->nblocks || first->run_blocks > e->nblocks - b0 ||
        verts > KJ_G3_MAX_VERTS - fb->frame.vert_count ||
        nidx > KJ_G3_MAX_INDICES - fb->frame.index_count ||
        total > KJ_G3_MAX_MATRICES - fb->pool_count ||
        total > KJ_G3_MAX_MATRICES - fb->frame.matrix_count || run_batches > KJ_G3_MAX_BATCHES ||
        first->run_matrices > max_cap || first_need > max_cap) {
        return true;
    }
    for (uint32_t i = 0; i < first->run_blocks; ++i) {
        if (e->blocks[b0 + i].segment_need > max_cap) {
            return true;
        }
    }
    bool reuse = false;
    if (batch_matches_state()) {
        const uint32_t cap = (s_batch->flags & KJ_G3_BATCH_LIT) ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE;
        if (s_batch->matrix_count <= cap && first_need <= cap - s_batch->matrix_count) {
            reuse = true;
        }
    }
    const uint32_t new_batches = (reuse ? 0u : 1u) + (run_batches - 1u);
    if (new_batches > KJ_G3_MAX_BATCHES - fb->frame.batch_count) {
        return true;
    }
    if (reuse) {
        return false;
    }
    close_batch();
    if (!open_batch()) {
        return true;
    }
    return false;
}

/* Replay a run of cross-referencing blocks as one unit. State events between
 * its blocks still execute; blocks append into the batch prepared above,
 * rotating to a fresh batch when a block starts a new batch segment. */
static uint32_t dl_replay_run(dl_entry *e, const uint32_t *words, uint32_t k, const dl_block *first,
                              bool regen, int list_vis, uint32_t *last_block_v0,
                              uint32_t *last_block_rel) {
    frame_buf *fb = &s_buf[s_build];
    const uint32_t count = first->run_blocks;
    const uint32_t b0 = (uint32_t)(first - e->blocks);
    bool culled = false;
    bool drop = false;
    uint32_t j = k;
    uint32_t run_batch_base = 0, run_vert_base = 0, cur_seq = 0;

#ifdef KJ_G3_CULL
    culled = dl_run_culled(e, first, list_vis);
#else
    (void)list_vis;
#endif
    if (!culled) {
        uint32_t verts = 0, nidx = 0;
        for (uint32_t i = 0; i < count; ++i) {
            verts += e->blocks[b0 + i].nverts;
            nidx += e->blocks[b0 + i].nidx;
        }
        drop = dl_run_drop(e, first, verts, nidx);
    }
    if (!culled && !drop) {
        run_batch_base = fb->frame.batch_count - 1u;
        run_vert_base = fb->frame.vert_count;
    }
    uint32_t left = count;
    while (left > 0u && j < e->nevents) {
        const uint32_t ev = e->events[j++];
        if (ev & DL_EV_BLOCK) {
            --left;
            const dl_block *b = &e->blocks[ev & ~DL_EV_BLOCK];
            if (culled) {
#ifdef KJ_G3_CULL
#ifndef HGSS_PROFILE_OFF
                ++s_cull_blocks;
                s_cull_verts += b->nverts;
                s_cull_tris += b->nidx / 3u;
                ++s_work.block_cull_skips;
#endif
#endif
            } else if (drop) {
                ++fb->frame.dropped_verts;
            } else if (b->batch_seq < cur_seq) {
                drop = true;
                ++fb->frame.dropped_verts;
            } else {
                while (cur_seq < b->batch_seq) {
                    close_batch();
                    if (!open_batch()) {
                        drop = true;
                        break;
                    }
                    ++cur_seq;
                }
                if (drop) {
                    ++fb->frame.dropped_verts;
                } else {
                    uint32_t v0;
                    if (!dl_append_run_block(e, b, run_vert_base, first->first_vert, run_batch_base,
                                             &v0)) {
                        drop = true;
                        ++fb->frame.dropped_verts;
                    } else {
                        if (e->texgen_baked && regen) {
                            dl_regen_block(e, b, v0);
                        }
#ifndef HGSS_PROFILE_OFF
                        ++s_work.block_appends;
                        s_work.emitted_verts += b->nverts;
                        s_work.emitted_indices += b->nidx;
#endif
                        *last_block_v0 = v0;
                        *last_block_rel = b->first_vert;
                    }
                }
            }
        } else {
            const uint32_t off = ev & 0xFFFFFu;
            replay_exec(ev >> 20, words + off);
        }
    }
    return j - 1u;
}

/* State prefix snapshots (see dl_state_replay for the state-only case):
 * the leading state run of a mixed list restores through the same capture
 * and apply. Declared here because dl_replay_impl runs blocks too. */
static uint32_t dl_pure_mask(const uint32_t *w, size_t n, uint32_t *commands, size_t *end);
static void dl_state_capture(dl_state *st, uint32_t mask, uint32_t commands);
static void dl_state_apply(const dl_state *st);
#ifdef KJ_DL_VERIFY
static void dl_state_verify(const dl_state *st, const uint32_t *words);
#endif

/* Exit-state restore shared by the event-loop tail and the whole-list cull
 * shortcut: identical fields, identical prim rebasing. When no block
 * appended, last_block_v0/last_block_rel are the list-start defaults the
 * prim_verts formula already handles. */
static void dl_replay_tail_restore(dl_entry *e, uint32_t last_block_v0, uint32_t last_block_rel) {
    s_color_gpu = s_color_pending = false;
    s_color = e->exit.color;
    memcpy(s_coord, e->exit.coord, sizeof(s_coord));
    s_texcoord[0] = e->exit.texcoord[0];
    s_texcoord[1] = e->exit.texcoord[1];
    s_texcoord_raw[0] = e->exit.texcoord_raw[0];
    s_texcoord_raw[1] = e->exit.texcoord_raw[1];
    s_in_begin = e->exit.in_begin;
    s_primitive = e->exit.primitive;
    s_prim_count = e->exit.prim_count;
    s_strip_parity = e->exit.strip_parity;
    /* open primitives continue from the last block's vertices */
    for (int i = 0; i < 4; ++i) {
        s_prim_verts[i] = e->exit.prim_rel[i] - last_block_rel + last_block_v0;
    }
    update_color_rgba();
}

#ifdef KJ_G3_CULL
/* Written-state mask for the whole-list cull snapshot, from the recorded
 * events. False when an event's result cannot be reproduced from a snapshot:
 * matrix and stack commands (a fixed-clip list has none), light vectors (they
 * read the entry vector matrix), SWAP, and the geometry tests (game-visible
 * register writes that must execute). Every admitted command is an absolute
 * setter, so the captured end state equals executing the events whenever the
 * hit key matched -- which is what put us on this replay. */
static bool dl_cull_snap_mask(const dl_entry *e, const uint32_t *words, uint32_t *mask_out,
                              uint32_t *commands_out) {
    uint32_t mask = 0, commands = 0;
    for (uint32_t k = 0; k < e->nevents; ++k) {
        const uint32_t ev = e->events[k];
        if (ev & DL_EV_BLOCK) {
            continue;
        }
        const unsigned op = ev >> 20;
        const uint32_t param = words[ev & 0xFFFFFu];
        ++commands;
        switch (op) {
        case 0x20:
            mask |= PS_COLOR;
            break;
        case 0x29:
            mask |= PS_ATTR;
            break;
        case 0x2A:
            mask |= PS_TEXP;
            break;
        case 0x2B:
            mask |= PS_PLTT;
            break;
        case 0x30:
            mask |= PS_DIFAMB | ((param & 0x8000u) != 0 ? PS_COLOR : 0u);
            break;
        case 0x31:
            mask |= PS_SPEEMI;
            break;
        case 0x33:
            mask |= PS_LCOL << ((param >> 30) & 3u);
            break;
        case 0x34:
            mask |= PS_SHIN;
            break;
        case 0x40:
        case 0x41:
            mask |= PS_BEGIN;
            break;
        case 0x60:
            mask |= PS_VP;
            break;
        default:
            if ((op >= 0x10 && op <= 0x1C) || op == 0x32 || op == 0x50 ||
                (op >= 0x70 && op <= 0x72)) {
                return false;
            }
            break;
        }
    }
    *mask_out = mask;
    *commands_out = commands;
    return true;
}
#endif

static void dl_replay_impl(dl_entry *e, const uint32_t *words, bool regen) {
    uint32_t list_v0 = s_buf[s_build].frame.vert_count;
    uint32_t last_block_v0 = list_v0, last_block_rel = 0;
    int list_vis = 0;
#ifdef KJ_G3_CULL
    /* Discarded scenes keep their unculled counts (nothing is drawn). A
     * list without matrix commands is classified once: wholly outside
     * skips every block, wholly inside tests none. */
    list_vis = 1;
    if (s_capture_scene && e->nblocks != 0) {
        list_vis = e->fixed_clip ? replay_visibility(e->lo, e->hi) : 0;
    }
    /* Lazy whole-list cull (the anti-D6): the snapshot is captured only at
     * the end of a replay that already executed the list wholly outside, so
     * nothing is paid at record time. A later wholly-culled replay restores
     * it instead of re-executing every state event and re-testing every
     * block. An open primitive never shortcuts: its last block must append
     * so the strip continues from real vertices. */
    if (list_vis < 0 && !e->exit.in_begin && (e->reads[0] & DL_HAS_VERTEX_DATA) != 0 &&
        e->cull_snap != NULL && e->cull_snap->mask != 0) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.cull_list_hits;
        s_cull_blocks += e->nblocks;
        s_cull_verts += e->nverts;
        for (uint32_t b = 0; b < e->nblocks; ++b) {
            s_cull_tris += e->blocks[b].nidx / 3u;
        }
        s_work.block_cull_skips += e->nblocks;
#endif
        replay_apply(e->cull_snap);
        dl_replay_tail_restore(e, last_block_v0, last_block_rel);
        return;
    }
#endif
    /* Leading state run: an identical prefix restores its end state instead
     * of re-executing BEGIN/material/matrix setters through the dispatcher.
     * dl_pure_mask proves the run is absolute setters only. The caller has
     * just checked the whole list against the retained words
     * (kj_g3_dl_content_same), or replaced them and cleared this snapshot
     * (dl_drop_recording), so a nonzero mask means the prefix is unchanged. */
    uint32_t k = 0;
    {
        dl_state *st = e->snap;
        const bool hit = st != NULL && st->mask != 0;
        if (hit) {
#ifdef KJ_DL_VERIFY
            for (; k < e->nevents; ++k) {
                const uint32_t ev = e->events[k];
                if ((ev & DL_EV_BLOCK) || (ev & 0xFFFFFu) >= st->split) {
                    break;
                }
                replay_exec(ev >> 20, words + (ev & 0xFFFFFu));
            }
            dl_state_verify(st, words);
#else
            replay_apply(st);
            k = st->first_tail;
#ifndef HGSS_PROFILE_OFF
            ++s_work.prefix_hits;
            s_work.prefix_events += st->first_tail;
#endif
#endif
        } else {
            size_t split = 0;
            uint32_t commands = 0;
            const uint32_t mask = dl_pure_mask(words, e->count, &commands, &split);
#ifndef HGSS_PROFILE_OFF
            if (split == 0) {
                ++s_work.prefix_nosplit;
            } else if (mask == 0) {
                ++s_work.prefix_impure;
            }
#endif
            if (mask != 0 && st == NULL) {
                st = e->snap = dl_alloc(sizeof(dl_state));
            }
            /* Execute exactly the events the prefix words cover: a state
             * event at or after the split is not part of the snapshot and
             * must keep running on every hit. Offsets are non-decreasing in
             * event order, so the first one at or past the split ends the
             * run; block events always follow one. */
            for (; mask != 0 && k < e->nevents; ++k) {
                const uint32_t ev = e->events[k];
                if ((ev & DL_EV_BLOCK) || (ev & 0xFFFFFu) >= split) {
                    break;
                }
                replay_exec(ev >> 20, words + (ev & 0xFFFFFu));
            }
            if (st != NULL) {
                st->mask = 0;
                if (mask != 0) {
                    dl_state_capture(st, mask, commands);
                    st->split = (uint32_t)split;
                    st->first_tail = k;
#ifndef HGSS_PROFILE_OFF
                    ++s_work.prefix_captures;
#endif
                }
            }
        }
    }

    for (; k < e->nevents; ++k) {
        const uint32_t ev = e->events[k];
        if (ev & DL_EV_BLOCK) {
            const dl_block *b = &e->blocks[ev & ~DL_EV_BLOCK];
            if (b->run_blocks > 1u) {
                k = dl_replay_run(e, words, k, b, regen, list_vis, &last_block_v0, &last_block_rel);
                continue;
            }
            uint32_t v0;
#ifdef KJ_G3_CULL
            /* An open primitive at the list's end continues from the last
             * block's vertices: that block always appends. Discarded
             * scenes keep their uncull counts (nothing is drawn). */
            if (list_vis != 1 && !(e->exit.in_begin && (ev & ~DL_EV_BLOCK) + 1u == e->nblocks) &&
                (list_vis < 0 || replay_visibility(b->lo, b->hi) < 0)) {
#ifndef HGSS_PROFILE_OFF
                ++s_cull_blocks;
                s_cull_verts += b->nverts;
                s_cull_tris += b->nidx / 3u;
                ++s_work.block_cull_skips;
#endif
                continue;
            }
#endif
            if (!dl_append_block(e, b, e->texgen_baked && regen, &v0)) {
                ++s_buf[s_build].frame.dropped_verts;
                continue;
            }
            if (e->texgen_baked && regen) {
                dl_regen_block(e, b, v0);
            }
#ifndef HGSS_PROFILE_OFF
            ++s_work.block_appends;
            s_work.emitted_verts += b->nverts;
            s_work.emitted_indices += b->nidx;
#endif
            last_block_v0 = v0;
            last_block_rel = b->first_vert;
        } else {
            const uint32_t off = ev & 0xFFFFFu;
            replay_exec(ev >> 20, words + off);
        }
    }
    if ((e->reads[0] & DL_HAS_VERTEX_DATA) == 0) {
        /* Every command was replayed. No vertex-data operations were baked
         * into blocks, so retain the live command results, including colour,
         * tests and primitive state, rather than a previous entry's exit. */
#ifndef HGSS_PROFILE_OFF
        ++s_work.whole_list_reuse;
#endif
        return;
    }
#ifdef KJ_G3_CULL
    /* Capture the end state after a replay that already ran the list wholly
     * outside; the next such replay takes the shortcut above. */
    if (list_vis < 0 && !e->exit.in_begin && (e->cull_snap == NULL || e->cull_snap->mask == 0)) {
        uint32_t mask = 0, commands = 0;
        if (dl_cull_snap_mask(e, words, &mask, &commands)) {
            dl_state *cs = e->cull_snap;
            if (cs == NULL) {
                cs = e->cull_snap = dl_alloc(sizeof(dl_state));
            }
            if (cs != NULL) {
                dl_state_capture(cs, mask, commands);
#ifndef HGSS_PROFILE_OFF
                ++s_work.cull_list_captures;
#endif
            }
        }
    }
#endif
#ifdef KJ_G3_REPLAY_DIAG
    const bool tail_timed = s_coarse_sample && s_replay_stage_sel == REPLAY_STAGE_TAIL;
    const u64 tail_start = tail_timed ? svcGetSystemTick() : 0;
#endif
    dl_replay_tail_restore(e, last_block_v0, last_block_rel);
#ifdef KJ_G3_REPLAY_DIAG
    if (tail_timed) {
        s_replay_tail_ticks += svcGetSystemTick() - tail_start;
    }
#endif
}

static void dl_replay(dl_entry *e, const uint32_t *words, bool regen) {
#ifndef HGSS_PROFILE_OFF
    const u64 t = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
    dl_replay_impl(e, words, regen);
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_replay += svcGetSystemTick() - t;
#ifdef KJ_G3_REPLAY_DIAG
        ++s_replay_calls;
#endif
    }
#endif
}

#endif
