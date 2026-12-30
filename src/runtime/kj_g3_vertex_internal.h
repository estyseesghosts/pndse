/*
 * kj_g3_vertex_internal.h: recording and frame storage, lifecycle entry points, batching
 * and vertex submission.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_VERTEX_INTERNAL_H
#define KJ_G3_VERTEX_INTERNAL_H

#include "kj_g3_shading_internal.h"
#include "kj_g3_pool_internal.h"

/* Recording state (one list at a time; lists do not nest). Declared here,
 * before submit_vertex, because recording captures texgen sources there. */
typedef struct dl_rec {
    bool active, bad, has_matrix, vecdep;
    const uint32_t *base;
    uint32_t events[DL_MAX_EVENTS];
    uint32_t nevents;
    dl_block blocks[DL_MAX_EVENTS];
    uint32_t nblocks;
    dl_import imports[DL_MAX_IMPORTS];
    uint32_t nimports;
    uint32_t block_import0;                /* first pending import of the open block */
    uint32_t block_v0, block_i0, block_b0; /* frame positions at block start */
    uint32_t v0, i0;                       /* frame positions at list start */
    int32_t texsrc[KJ_G3_MAX_VERTS][6];    /* per-vertex texgen source, raw, mode */
    uint32_t ntexsrc;
    bool texgen_bad, texgen_pending;
    bool import_source_bad, import_overflow;
    uint32_t entry_clipver;
    uint32_t palette_need;
    uint16_t block_batch[DL_MAX_EVENTS];
    uint16_t block_mtx[DL_MAX_EVENTS]; /* clip gid; bit 15: block at entry clip */
    uint8_t block_slot[DL_MAX_EVENTS]; /* stack slot the matrix came from, 0xFF: none */
    uint16_t run_parent[DL_MAX_EVENTS];
    uint16_t run_end[DL_MAX_EVENTS];
} dl_rec;

static dl_rec s_rec;
static uint32_t s_dl_recordings;

/* ------------------------------------------------------- frame storage */

typedef struct frame_buf {
    kj_g3_frame frame;
    kj_g3_vertex *verts;
    uint16_t *indices;
    kj_g3_matrix matrices[KJ_G3_MAX_MATRICES]; /* per-batch palette slices */
    /* Mirrors matrices index-for-index: entry i holds the frame-pool gid that
     * produced matrices[i], 0xFFFF for gid-less imported values. */
    uint16_t matrix_gids[KJ_G3_MAX_MATRICES];
    kj_g3_matrix pool[KJ_G3_MAX_MATRICES]; /* every clip matrix this frame (CPU only) */
    uint32_t pool_count;
    kj_g3_batch batches[KJ_G3_MAX_BATCHES];
    uint16_t vert_gmtx[KJ_G3_MAX_VERTS]; /* global matrix id per vertex (pool < 65536) */
    kj_lighting lighting[KJ_G3_MAX_LIGHTING];
    uint16_t vert_light[KJ_G3_MAX_VERTS];
    uint8_t vert_alpha[KJ_G3_MAX_VERTS];
} frame_buf;

/* The vertex ABI stores matrix ids and frame-local indices in uint16_t, and
 * the index-capacity checks add small constants to a u32 count. Prove those
 * narrowing/saturation assumptions at compile time rather than relying on a
 * comment next to each cast. */
_Static_assert(KJ_G3_MAX_VERTS <= 65536u, "frame indices must fit in uint16_t");
_Static_assert(KJ_G3_MAX_MATRICES <= 65536u, "matrix ids must fit in uint16_t");
_Static_assert(KJ_G3_MAX_INDICES <= UINT32_MAX - 3u, "index bound check must not wrap");

static frame_buf s_buf[2];
/* One-way lifetime gate: the DS geometry state is a live engine, not a
 * reusable object. Initialisation is valid once per process; a second call
 * after shutdown is refused rather than silently reusing stale live state. */
static bool s_lifecycle_used;
static int s_build;         /* index of the frame being built */
static bool s_have_display; /* a swap has happened */
static bool s_capture_requested = true;
static bool s_capture_scene = true;
#ifndef HGSS_PROFILE_OFF
static uint32_t s_captured_scenes, s_discarded_scenes;
static uint32_t s_skipped_producers;
static uint32_t s_capture_frame_fifo;
static uint64_t s_skipped_producer_fifo;
static bool s_producer_skipped;
static uint64_t s_discarded_vertices, s_discarded_indices;
#endif
static bool s_wide;
static kj_g3_stats s_stats;

/* Current batch bookkeeping. s_batch_ok caches "the open batch matches the
 * current material state": cleared by every material-state change and by
 * opening/closing a batch, so the per-vertex path tests one flag. The slot
 * cache remembers the palette slot of the current clip matrix in the open
 * batch. */
static bool s_batch_ok;
static uint32_t s_slot_gid = UINT32_MAX;
static int s_slot_idx;
static uint32_t s_color_rgba; /* packed r,g,b,a of the current colour + polygon alpha */
static kj_g3_batch *s_batch;
static uint32_t s_batch_first_vert;
static uint32_t s_batch_key_attr, s_batch_key_tex, s_batch_key_pltt, s_batch_key_vp;
static uint32_t s_palette_gid[KJ_G3_PALETTE]; /* global matrix id per palette slot */
static uint32_t s_cur_gmtx;                   /* global matrix id of the current clip */
static uint32_t s_cur_gmtx_version;
static uint32_t s_current_light_gen, s_batch_light_gen;
static uint16_t s_current_light_id;

/* Primitive assembly: indices (into the frame) of this BEGIN's recent
 * vertices. */
static uint32_t s_prim_verts[4];
static uint32_t s_prim_count; /* vertices since BEGIN */
static uint32_t s_strip_parity;

static void update_color_rgba(void);

static void resolve_color(void) {
    if (s_color_pending) {
        s_color = kj_lighting_color(s_latched_normal, &s_latched_light);
        s_color_pending = false;
    }
}

void kj_g3_init(const kj_g3_storage *storage) {
    if (s_lifecycle_used) {
        NitroPort_Log("[g3] init after shutdown is unsupported; state left invalid");
        return;
    }
    s_lifecycle_used = true;
    for (int i = 0; i < 2; ++i) {
        s_buf[i].verts = storage->verts[i];
        s_buf[i].indices = storage->indices[i];
    }
    kj_g3_mtx_identity(&s_proj);
    kj_g3_mtx_identity(&s_pos);
    kj_g3_mtx_identity(&s_vec);
    kj_g3_mtx_identity(&s_tex);
    clip_changed();
    /* LIGHT_VECTOR derives the half vector only when the direction changes:
     * start from the half of the zero direction so half = f(direction)
     * always holds, whichever path (execution or snapshot) set it. */
    for (unsigned i = 0; i < 4; ++i) {
        s_light_half[i][2] = -KJ_G3_FX_ONE / 2;
    }
    if (!s_products_made) {
        make_products();
    }
    update_color_rgba();
}

void kj_g3_set_wide(bool wide) {
    s_wide = wide;
}

void kj_g3_set_capture(bool capture) {
#ifndef HGSS_PROFILE_OFF
    if (s_producer_skipped) {
        s_skipped_producer_fifo += s_capture_frame_fifo;
    }
    s_capture_frame_fifo = 0;
    s_producer_skipped = false;
#endif
    s_capture_requested = capture;
    if (s_buf[s_build].frame.vert_count == 0 && !s_in_begin) {
        if (s_capture_scene != capture) {
#ifndef HGSS_PROFILE_OFF
            ++s_work.epoch_bump_capture;
            ++s_work.epoch_bump_total;
#endif
            matrix_ids_changed(); /* a discarded scene's ids name no matrix */
        }
        s_capture_scene = capture;
    }
}

/* Render-only game producers call this before traversing their scene. Game
 * updates stay outside the gate. Refuse to suppress a producer if another
 * producer already started this scene; its pending geometry must finish. */
int NitroPort_SkipSceneBuild(void) {
    if (s_capture_requested || s_in_begin || s_buf[s_build].frame.vert_count != 0) {
        return 0;
    }
#ifndef HGSS_PROFILE_OFF
    ++s_skipped_producers;
    s_producer_skipped = true;
#endif
    return 1;
}

void kj_g3_get_stats(kj_g3_stats *out) {
    *out = s_stats;
}

const kj_g3_frame *kj_g3_take_frame(void) {
    return s_have_display ? &s_buf[s_build ^ 1].frame : NULL;
}

static frame_buf *build(void) {
    return &s_buf[s_build];
}

/* The current clip matrix as a global (frame) matrix id, pushing it into
 * the frame's matrix list when it changed. */
static bool current_gmtx(uint32_t *out) {
    frame_buf *fb = build();

    if (s_cur_gmtx_version != s_clip_version || fb->pool_count == 0) {
        if (fb->pool_count >= KJ_G3_MAX_MATRICES) {
            return false;
        }
        if (s_capture_scene) {
            const kj_g3_mtx *c = clip_matrix();
            kj_g3_matrix *dst = &fb->pool[fb->pool_count];
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    dst->m[i][j] = (float)c->m[i][j] * (1.0f / 4096.0f);
                }
            }
        }
        s_cur_gmtx = fb->pool_count++;
        s_cur_gmtx_version = s_clip_version;
        if (s_pos_slot != NO_SLOT) {
#ifndef HGSS_PROFILE_OFF
            ++s_work.id_retag;
#endif
            s_slot_matrix_id[s_pos_slot] = s_cur_gmtx;
            s_slot_matrix_epoch[s_pos_slot] = s_matrix_epoch;
        } else if (s_scaled_slot != NO_SLOT) {
            s_scaled[s_scaled_slot].matrix_id = s_cur_gmtx;
            s_scaled[s_scaled_slot].matrix_epoch = s_matrix_epoch;
        }
    }
    *out = s_cur_gmtx;
    return true;
}

/* s_pos was just restored from slot `i`. */
static void use_slot_matrix_id(unsigned i) {
    s_pos_slot = (int)i;
    if (s_slot_matrix_epoch[i] == s_matrix_epoch) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.id_hit;
#endif
        s_cur_gmtx = s_slot_matrix_id[i];
        s_cur_gmtx_version = s_clip_version;
    }
#ifndef HGSS_PROFILE_OFF
    else {
        ++s_work.id_miss;
    }
#endif
}

/* s_pos was just restored from slot `i` and then scaled by `scale`. */
static void use_scaled_slot(unsigned i, const uint32_t *scale) {
    scaled_slot *const s = &s_scaled[i];

    s_scaled_slot = (int)i;
    if (s->scale[0] != scale[0] || s->scale[1] != scale[1] || s->scale[2] != scale[2]) {
        memcpy(s->scale, scale, sizeof(s->scale));
        forget_scaled_slot(i);
    }
    if (s->matrix_epoch == s_matrix_epoch) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.scaled_hit;
#endif
        s_cur_gmtx = s->matrix_id;
        s_cur_gmtx_version = s_clip_version;
    }
#ifndef HGSS_PROFILE_OFF
    else {
        ++s_work.scaled_miss;
    }
#endif
}

static const uint8_t EXPAND5[32] = {
    0,   8,   16,  24,  33,  41,  49,  57,  66,  74,  82,  90,  99,  107, 115, 123,
    132, 140, 148, 156, 165, 173, 181, 189, 198, 206, 214, 222, 231, 239, 247, 255,
};

static void update_color_rgba(void) {
    const unsigned a = (s_attr >> 16) & 31u;
    if (s_color_gpu && s_color_pending) {
        s_color_rgba = (s_color_rgba & 0x00FFFFFFu) | ((uint32_t)EXPAND5[a] << 24);
        return;
    }
    resolve_color();
    s_color_rgba = (uint32_t)EXPAND5[s_color & 31u] |
                   ((uint32_t)EXPAND5[(s_color >> 5) & 31u] << 8) |
                   ((uint32_t)EXPAND5[(s_color >> 10) & 31u] << 16) | ((uint32_t)EXPAND5[a] << 24);
}

static void material_changed(void) {
    s_batch_ok = false;
}

/* Set while a display list is recorded for baked replay: its NORMALs are
 * lit once on the CPU (the exact oracle) and the retained block carries
 * literal colours. Static scenery then costs neither per-vertex CPU replay
 * nor per-vertex PICA lighting on every later frame. Coffeepot
 * 3d-scene-optimisation.md, "Baked lighting": baked work costs no
 * per-frame time; the O3DS log at 2524e88 measured 11.3 ms of P3D per
 * picture with every Goldenrod map vertex lit in the shader. */
static bool s_bake_lighting;

static void normal_color(uint32_t value) {
#ifdef KJ_G3_GPU_LIGHTING
    if (!s_bake_lighting) {
        if (s_checked_lighting_gen != s_lighting_gen) {
            s_gpu_context_ok = true;
            for (unsigned i = 0; i < 4; ++i) {
                if (!(s_attr & (1u << i))) {
                    continue;
                }
                for (unsigned c = 0; c < 3; ++c) {
                    s_gpu_context_ok = s_gpu_context_ok && s_light_dir[i][c] >= -16384 &&
                                       s_light_dir[i][c] <= 16383 && s_light_half[i][c] >= -16384 &&
                                       s_light_half[i][c] <= 16383;
                }
            }
            s_checked_lighting_gen = s_lighting_gen;
        }
        int32_t normal[3];
        for (unsigned i = 0; i < 3; ++i) {
            normal[i] = sign_bits(value >> (i * 10), 10) * 8;
        }
        transform_vector(normal, &s_vec, s_latched_normal);
        bool fits = s_gpu_context_ok;
        for (unsigned i = 0; i < 3; ++i) {
            fits = fits && s_latched_normal[i] >= -8192 && s_latched_normal[i] <= 8191;
        }
        if (fits) {
#ifndef HGSS_PROFILE_OFF
            if (s_coarse_sample) {
                ++s_sample_normals;
            }
#endif
            if (s_latched_light_gen != s_lighting_gen) {
                memset(&s_latched_light, 0, sizeof(s_latched_light));
                memcpy(s_latched_light.direction, s_light_dir, sizeof(s_light_dir));
                memcpy(s_latched_light.half, s_light_half, sizeof(s_light_half));
                memcpy(s_latched_light.shininess, s_shininess, sizeof(s_shininess));
                s_latched_light.enabled = s_attr & 15u;
                s_latched_light.use_shininess = s_use_shininess;
                for (unsigned c = 0; c < 3; ++c) {
                    s_latched_light.emission[c] = s_emission >> (c * 5) & 31u;
                }
                for (unsigned i = 0; i < 4; ++i) {
                    if (!(s_attr & (1u << i))) {
                        continue;
                    }
                    if (s_light_terms_dirty & (1u << i)) {
                        update_light_terms(i);
                    }
                    memcpy(s_latched_light.ambient[i], s_light_terms[i].ambient, 3);
                    memcpy(s_latched_light.diffuse[i], s_light_terms[i].diffuse, 3);
                    memcpy(s_latched_light.specular[i], s_light_terms[i].specular, 3);
                }
                s_latched_light_gen = s_lighting_gen;
                material_changed();
            }
            if (!s_color_gpu) {
                material_changed();
            }
            uint64_t bits = 0;
            for (unsigned i = 0; i < 3; ++i) {
                bits |= (uint64_t)((uint32_t)s_latched_normal[i] & 16383u) << (14 * i);
            }
            s_normal_low = (uint32_t)bits;
            s_normal_high = ((uint32_t)(bits >> 32) & 31u) << 19 |
                            ((uint32_t)(bits >> 37) & 31u) << 24 | 0x80000000u;
            s_color_gpu = s_color_pending = true;
            return;
        }
    }
#endif
    s_color_gpu = s_color_pending = false;
    s_color = shade(value);
    update_color_rgba();
}

/* Exact CPU lighting for a context overflow, without dropping geometry. */
static bool lighting_context_overflow(void) {
    resolve_color();
    s_color_gpu = false;
    update_color_rgba();
    return false;
}

static bool current_lighting(void) {
    frame_buf *fb = build();
    if (s_current_light_gen == s_latched_light_gen && fb->frame.lighting_count != 0) {
        return true;
    }
    if (fb->frame.lighting_count >= KJ_G3_MAX_LIGHTING) {
        return lighting_context_overflow();
    }
    s_current_light_id = (uint16_t)fb->frame.lighting_count++;
    fb->lighting[s_current_light_id] = s_latched_light;
    s_current_light_gen = s_latched_light_gen;
    return true;
}

static void close_batch(void) {
    s_batch = NULL;
    s_batch_ok = false;
    s_slot_gid = UINT32_MAX;
}

/* Recording only: a connected strip touches at most 10 matrices, so start a
 * primitive group with room for them instead of making the live path copy
 * vertices into a new batch mid-strip. Ordinary drawing is untouched. */
static bool rec_palette_room(void) {
    if (!s_rec.active || s_rec.palette_need == 0 || s_batch == NULL || !s_batch_ok) {
        return true;
    }
    const uint32_t cap = (s_batch->flags & KJ_G3_BATCH_LIT) ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE;
    return s_batch->matrix_count <= cap && cap - s_batch->matrix_count >= s_rec.palette_need;
}

/* BEGIN: rec_command has already closed the block before it. */
static void rec_primitive_start(void) {
    if (!rec_palette_room()) {
        close_batch();
    }
}

static void rec_close_block(void);
static void rec_open_block(void);

static void rec_primitive_vertex(void) {
    if (!s_rec.active || s_rec.palette_need == 0 || s_batch == NULL || !s_batch_ok) {
        return;
    }
    /* Literal divisors: ARM11 has no hardware divide, so a runtime `% group`
     * compiles to __aeabi_uidivmod on every recorded vertex. `% 3u` and
     * `% 4u` become multiply/shift sequences. */
    const bool group_boundary = s_primitive == 0   ? (s_prim_count % 3u == 0u)
                                : s_primitive == 1 ? (s_prim_count % 4u == 0u)
                                                   : false;
    if (group_boundary && !rec_palette_room()) {
        /* A block draws into one batch: end it before the batch changes. */
        rec_close_block();
        close_batch();
        rec_open_block();
    }
}

static bool open_batch(void) {
    frame_buf *fb = build();
    if (s_color_gpu) {
        current_lighting();
    }

    if (fb->frame.batch_count >= KJ_G3_MAX_BATCHES) {
        ++fb->frame.dropped_batches;
        return false;
    }
    s_batch = &fb->batches[fb->frame.batch_count++];
    memset(s_batch, 0, sizeof(*s_batch));
    s_batch->first_index = fb->frame.index_count;
    s_batch->first_matrix = 0xFFFF;
    s_batch->poly_attr = s_attr;
    s_batch->tex_param = s_tex_param;
    s_batch->tex_pltt = s_tex_pltt;
    s_batch->viewport = s_viewport;
    if (s_color_gpu) {
        s_batch->flags = KJ_G3_BATCH_LIT | ((uint32_t)s_current_light_id << 16);
    }
    s_batch_light_gen = s_color_gpu ? s_latched_light_gen : 0;
    {
        const unsigned alpha = (s_attr >> 16) & 31u;
        const unsigned fmt = (s_tex_param >> 26) & 7u;
        const unsigned mode = (s_attr >> 4) & 3u;
        if ((alpha > 0 && alpha < 31) || fmt == 1 || fmt == 6) {
            s_batch->flags |= KJ_G3_BATCH_TRANSLUCENT;
        }
        if (mode == 3) {
            s_batch->flags |= KJ_G3_BATCH_SHADOW;
        }
    }
    s_batch_first_vert = fb->frame.vert_count;
    s_batch_key_attr = s_attr;
    s_batch_key_tex = s_tex_param;
    s_batch_key_pltt = s_tex_pltt;
    s_batch_key_vp = s_viewport;
    s_batch_ok = true;
    s_slot_gid = UINT32_MAX;
    return true;
}

/* Palette slot of global matrix `gid` in the open batch, adding it if
 * there is room; -1 when the palette is full. */
static int palette_slot(uint32_t gid) {
    const uint16_t count = s_batch->matrix_count;

    for (int i = count - 1; i >= 0; --i) {
        if (s_palette_gid[i] == gid) {
            return i;
        }
    }
    if (count >= ((s_batch->flags & KJ_G3_BATCH_LIT) ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE)) {
        return -1;
    }
    /* A batch's palette must be a contiguous slice of the frame's matrix
     * list: copy the matrix to the slice's end. */
    frame_buf *fb = build();
    if (s_batch->first_matrix == 0xFFFF) {
        s_batch->first_matrix = (uint16_t)fb->frame.matrix_count;
    }
    if (fb->frame.matrix_count >= KJ_G3_MAX_MATRICES) {
        return -1;
    }
    if (s_capture_scene) {
#if KJ_G3_POOL_OBSERVER
        kj_g3_pool_shadow_file(&fb->pool[gid], count);
#endif
        fb->matrices[fb->frame.matrix_count] = fb->pool[gid];
        fb->matrix_gids[fb->frame.matrix_count] = (uint16_t)gid;
    }
    ++fb->frame.matrix_count;
    s_palette_gid[count] = gid;
    s_batch->matrix_count = count + 1;
    return count;
}

/* Palette slot of matrix VALUE `m` in the open batch, adding it if absent.
 * Imported vertices carry no pool gid at replay, so they match the values the
 * open batch already holds. */
static int palette_slot_matrix(const kj_g3_matrix *m) {
    const uint16_t count = s_batch->matrix_count;
    const uint32_t cap = (s_batch->flags & KJ_G3_BATCH_LIT) ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE;
    frame_buf *fb = build();

    if (s_batch->first_matrix != 0xFFFF && s_capture_scene) {
        for (int i = count - 1; i >= 0; --i) {
            const kj_g3_matrix *have = &fb->matrices[s_batch->first_matrix + i];
            if (memcmp(have, m, sizeof(*have)) == 0) {
                return i;
            }
        }
    }
    if (count >= cap) {
        return -1;
    }
    if (s_batch->first_matrix == 0xFFFF) {
        s_batch->first_matrix = (uint16_t)fb->frame.matrix_count;
    }
    if (fb->frame.matrix_count >= KJ_G3_MAX_MATRICES) {
        return -1;
    }
    if (s_capture_scene) {
#if KJ_G3_POOL_OBSERVER
        kj_g3_pool_shadow_file(m, count);
#endif
        fb->matrices[fb->frame.matrix_count] = *m;
        fb->matrix_gids[fb->frame.matrix_count] = 0xFFFFu;
    }
    ++fb->frame.matrix_count;
    s_palette_gid[count] = UINT32_MAX;
    s_batch->matrix_count = count + 1;
    return count;
}

static bool batch_matches_state(void) {
    if (s_batch_ok) {
        return true;
    }
    s_batch_ok = s_batch != NULL && s_batch_key_attr == s_attr && s_batch_key_tex == s_tex_param &&
                 s_batch_key_pltt == s_tex_pltt && s_batch_key_vp == s_viewport &&
                 (!s_color_gpu ||
                  ((s_batch->flags & KJ_G3_BATCH_LIT) && s_batch_light_gen == s_latched_light_gen));
    return s_batch_ok;
}

static inline int cached_slot(uint32_t gid) {
    if (gid == s_slot_gid) {
        return s_slot_idx;
    }
    const int slot = palette_slot(gid);
    if (slot >= 0) {
        s_slot_gid = gid;
        s_slot_idx = slot;
    }
    return slot;
}

/* A vertex of the open batch for frame vertex `v`: vertices emitted before
 * the batch opened are copied into it with their matrix remapped. */
static bool local_vertex(uint32_t v, uint32_t *out) {
    frame_buf *fb = build();

    if (v >= s_batch_first_vert) {
        *out = v;
        return true;
    }
    if (fb->frame.vert_count >= KJ_G3_MAX_VERTS) {
        return false;
    }
    const int slot = palette_slot(fb->vert_gmtx[v]);
    if (slot < 0) {
        return false;
    }
    const uint32_t n = fb->frame.vert_count++;
    if (s_rec.active && fb->vert_gmtx[v] != s_cur_gmtx && !s_rec.bad) {
        if (v < s_rec.v0 || n < s_rec.block_v0) {
            s_rec.bad = true;
            s_rec.import_source_bad = true;
        } else if (s_rec.nimports >= DL_MAX_IMPORTS) {
            s_rec.bad = true;
            s_rec.import_overflow = true;
        } else {
            dl_import *imp = &s_rec.imports[s_rec.nimports++];
            imp->dest_vert = (uint16_t)(n - s_rec.block_v0);
            imp->source_vert = (uint16_t)(v - s_rec.v0);
            imp->source_block = 0;
            imp->matrix_gid = (uint16_t)fb->vert_gmtx[v];
            imp->source_seg = 0;
            imp->slot_flag = 0;
            imp->pad = 0;
        }
    }
    if (s_capture_scene) {
        fb->verts[n] = fb->verts[v];
        kj_g3_vertex *vertex = &fb->verts[n];
        if (vertex->pad & 0x80u) {
            const unsigned alpha = EXPAND5[(s_attr >> 16) & 31u];
            if (!(s_batch->flags & KJ_G3_BATCH_LIT) ||
                (s_batch->flags >> 16) != fb->vert_light[v] || fb->vert_alpha[v] != alpha) {
                int32_t normal[3];
                uint32_t rgba;
                memcpy(&rgba, &vertex->r, 4);
                kj_lighting_unpack_normal(rgba, vertex->mtx, vertex->pad, normal);
                const uint16_t color = kj_lighting_color(normal, &fb->lighting[fb->vert_light[v]]);
                vertex->r = EXPAND5[color & 31u];
                vertex->g = EXPAND5[(color >> 5) & 31u];
                vertex->b = EXPAND5[(color >> 10) & 31u];
                vertex->a = fb->vert_alpha[v];
                vertex->pad = 0;
                vertex->mtx = (uint8_t)slot;
            } else {
                vertex->mtx = (uint8_t)((vertex->mtx & 0xF8u) | slot);
            }
        } else {
            vertex->mtx = (uint8_t)slot;
        }
    }
    fb->vert_light[n] = fb->vert_light[v];
    fb->vert_alpha[n] = fb->vert_alpha[v];
    fb->vert_gmtx[n] = fb->vert_gmtx[v];
    *out = n;
    return true;
}

/* Cold drop bookkeeping shared by the triangle and vertex submission paths.
 * Keeping it out of line leaves the capacity checks in the callers, where
 * their return contracts are visible, without adding a call on the fast path. */
static void note_vertex_drop(frame_buf *fb) {
    ++fb->frame.dropped_verts;
}

/* Emit one triangle of frame vertices (a, b, c), batching by material. */
static void emit_triangle(uint32_t a, uint32_t b, uint32_t c) {
    frame_buf *fb = build();
    const unsigned alpha = (s_attr >> 16) & 31u;
    uint32_t la, lb, lc;

    if (alpha == 0) {
        /* Wireframe polygons: not supported by this backend yet. */
        ++fb->frame.unsupported;
        return;
    }
    if (fb->frame.index_count + 3 > KJ_G3_MAX_INDICES) {
        note_vertex_drop(fb);
        return;
    }
    if (s_batch_ok && a >= s_batch_first_vert && b >= s_batch_first_vert &&
        c >= s_batch_first_vert) {
        uint16_t *idx = fb->indices + fb->frame.index_count;
        idx[0] = (uint16_t)a;
        idx[1] = (uint16_t)b;
        idx[2] = (uint16_t)c;
        fb->frame.index_count += 3;
        s_batch->index_count += 3;
        return;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!batch_matches_state() && !open_batch()) {
            return;
        }
        if (local_vertex(a, &la) && local_vertex(b, &lb) && local_vertex(c, &lc)) {
            uint16_t *idx = fb->indices + fb->frame.index_count;
            idx[0] = (uint16_t)la;
            idx[1] = (uint16_t)lb;
            idx[2] = (uint16_t)lc;
            fb->frame.index_count += 3;
            s_batch->index_count += 3;
            return;
        }
        /* Palette or storage full: start a new batch and try once more. */
        close_batch();
    }
    note_vertex_drop(fb);
}

static void submit_vertex(void) {
    frame_buf *fb = build();
    uint32_t gid;

    if (!s_in_begin) {
        return;
    }
    if (fb->frame.vert_count >= KJ_G3_MAX_VERTS || !current_gmtx(&gid)) {
        note_vertex_drop(fb);
        return;
    }
    if ((s_tex_param >> 30) == 3) {
        const int32_t src[3] = {s_coord[0], s_coord[1], s_coord[2]};
        texgen(src, 3);
    }
    if (!batch_matches_state() && !open_batch()) {
        return;
    }
    int slot = cached_slot(gid);
    if (slot < 0) {
        close_batch();
        if (!open_batch()) {
            return;
        }
        slot = cached_slot(gid);
        if (slot < 0) {
            note_vertex_drop(fb);
            return;
        }
    }

    /* 16 bytes as four words: x|y, z|kj_g3_mtx, rgba, s|t (kj_g3_vertex layout) */
    const uint32_t n = fb->frame.vert_count++;
    uint32_t *w = (uint32_t *)&fb->verts[n];
    if (s_capture_scene) {
        w[0] = (uint16_t)s_coord[0] | ((uint32_t)(uint16_t)s_coord[1] << 16);
        w[1] = (uint16_t)s_coord[2] | ((uint32_t)slot << 16) | (s_color_gpu ? s_normal_high : 0);
        w[2] = s_color_gpu ? s_normal_low : s_color_rgba;
        w[3] = (uint16_t)s_texcoord[0] | ((uint32_t)(uint16_t)s_texcoord[1] << 16);
        if (s_rec.active) {
            /* Capture the texgen source for this vertex so replay can
             * regenerate texcoords under a changed texture matrix. The
             * index is bounded by the vert_count check above. */
            const unsigned mode = (unsigned)(s_tex_param >> 30);
            int32_t *dst = s_rec.texsrc[n - s_rec.v0];

            if (mode == 3) {
                dst[0] = s_coord[0];
                dst[1] = s_coord[1];
                dst[2] = s_coord[2];
                dst[3] = s_texcoord_raw[0];
                dst[4] = s_texcoord_raw[1];
                dst[5] = 3;
            } else if (s_rec.texgen_pending) {
                /* Baked texcoord came from the last TEXCOORD/NORMAL
                 * trigger; reproduce exactly that source, the raw in
                 * effect then, and its mode. */
                memcpy(dst, s_texgen_pending, sizeof(*s_rec.texsrc));
            } else {
                /* No trigger yet in this list: the baked texcoord came
                 * from inherited state we cannot reproduce. */
                memset(dst, 0, sizeof(*s_rec.texsrc));
                s_rec.texgen_bad = true;
            }
            s_rec.ntexsrc = (n - s_rec.v0) + 1u;
        }
    }
    fb->vert_gmtx[n] = (uint16_t)gid;
    fb->vert_light[n] = s_color_gpu ? s_current_light_id : 0xFFFFu;
    fb->vert_alpha[n] = EXPAND5[(s_attr >> 16) & 31u];
    s_slot_gid = gid;
    s_slot_idx = slot;

    /* Primitive assembly. */
    const uint32_t k = s_prim_count++;
    switch (s_primitive) {
    case 0: /* triangles */
        s_prim_verts[k % 3] = n;
        if (k % 3 == 2) {
            emit_triangle(s_prim_verts[0], s_prim_verts[1], s_prim_verts[2]);
        }
        break;
    case 1: /* quads */
        s_prim_verts[k % 4] = n;
        if (k % 4 == 3) {
            emit_triangle(s_prim_verts[0], s_prim_verts[1], s_prim_verts[2]);
            emit_triangle(s_prim_verts[0], s_prim_verts[2], s_prim_verts[3]);
        }
        break;
    case 2: /* triangle strip */
        if (k < 2) {
            s_prim_verts[k] = n;
        } else {
            if (s_strip_parity == 0) {
                emit_triangle(s_prim_verts[0], s_prim_verts[1], n);
            } else {
                emit_triangle(s_prim_verts[1], s_prim_verts[0], n);
            }
            s_strip_parity ^= 1;
            s_prim_verts[0] = s_prim_verts[1];
            s_prim_verts[1] = n;
        }
        break;
    case 3: /* quad strip: (0,1,3,2), (2,3,5,4), ... */
        if (k < 2) {
            s_prim_verts[k] = n;
        } else if (k % 2 == 0) {
            s_prim_verts[2] = n;
        } else {
            emit_triangle(s_prim_verts[0], s_prim_verts[1], n);
            emit_triangle(s_prim_verts[0], n, s_prim_verts[2]);
            s_prim_verts[0] = s_prim_verts[2];
            s_prim_verts[1] = n;
        }
        break;
    }
}

#endif
