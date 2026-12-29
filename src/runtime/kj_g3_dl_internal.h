/*
 * kj_g3_dl_internal.h: private boundary between the live G3 geometry engine
 * and the retained display-list storage. Include only from src/runtime.
 *
 * The store owns s_dl[], its replacement policy and the arena's wholesale
 * reset/release. It exposes no live DS state: matrices, lighting, primitive
 * assembly and the recording state stay in kj_g3.c.
 */
#ifndef KJ_G3_DL_INTERNAL_H
#define KJ_G3_DL_INTERNAL_H

#include "kj_bridge.h"
#include "kj_g3_matrix.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define DL_SLOTS 1024u
#define DL_MIN_WORDS 16u
#define DL_MAX_EVENTS 4096u /* s_rec's fixed arrays */
/* A vertex plan is compiled straight into the arena, not through s_rec. The
 * legendary cinematic's 10280-word model needs more than DL_MAX_EVENTS; when
 * refused, it was walked and then decoded in full by every draw. */
#define DL_MAX_PLAN_EVENTS 32768u
#define DL_MAX_IMPORTS 1024u
#define DL_NEVER_RECHECK_MASK 63u

typedef struct dl_key {
    uint32_t attr_pending, attr, tex_param, tex_pltt, viewport;
    uint32_t color, coord01, coord2;
    int32_t texcoord[2], texcoord_raw[2];
    uint32_t mtx_mode;
    int32_t texm[4][4];
    int32_t vec[3][3];
    int32_t light_dir[4][3], light_half[4][3];
    uint32_t light_color[4];
    uint32_t material[4];
    uint32_t use_shininess;
    uint32_t shininess[32];
} dl_key;

typedef struct dl_exit {
    uint16_t color;
    int16_t coord[3];
    int32_t texcoord[2], texcoord_raw[2];
    bool in_begin;
    int primitive;
    uint32_t prim_count, strip_parity;
    uint32_t prim_rel[4];
    bool prim_valid;
} dl_exit;

/* event: high bit set = BLOCK (index into blocks), else STATE (word offset) */
#define DL_EV_BLOCK 0x80000000u

/* A vertex the live path copied from an earlier batch into this one. Its
 * matrix is the source vertex's, not the block's; slot_flag encodes the
 * record-time stack slot and entry-clip aliasing flag (0xFF: none). */
typedef struct dl_import {
    uint16_t dest_vert;    /* block-relative offset of the copied vertex */
    uint16_t source_vert;  /* absolute index into the entry's vertex array */
    uint16_t source_block; /* entry block containing the source vertex */
    uint16_t matrix_gid;   /* record-time vert_gmtx (accounting and verify) */
    uint16_t source_seg;   /* run batch segment of the source */
    uint8_t slot_flag;
    uint8_t pad;
} dl_import;
_Static_assert(sizeof(dl_import) == 12u, "dl_import layout is part of the stored format");

typedef struct dl_block {
    uint32_t first_vert, nverts; /* into the entry's vertex array (copies included) */
    uint32_t first_idx, nidx;    /* relative to the block's first vertex */
    int16_t lo[3], hi[3];        /* object-space bounds of its vertices */
    uint16_t run_blocks;         /* consecutive blocks in this run (>1: first block) */
    uint16_t run_matrices;       /* max palette entries any one segment needs */
    uint16_t run_batches;        /* batch segments in the run (first block) */
    uint16_t run_palette;        /* sum of per-segment palette needs (first block) */
    uint16_t first_import;       /* index into the entry's import array */
    uint16_t nimports;           /* imports belonging to this block */
    uint16_t batch_seq;          /* this block's batch segment ordinal in the run */
    uint16_t segment_need;       /* first block of each segment: its palette need */
} dl_block;

/* Pure state-list snapshot groups (see dl_state_replay). */
enum {
    PS_MODE = 1u << 0,
    PS_PROJ = 1u << 1,
    PS_POS = 1u << 2,
    PS_VEC = 1u << 3,
    PS_TEX = 1u << 4,
    PS_LDIR = 1u << 5, /* four bits, one per light */
    PS_LCOL = 1u << 9, /* four bits */
    PS_DIFAMB = 1u << 13,
    PS_SPEEMI = 1u << 14,
    PS_SHIN = 1u << 15,
    PS_ATTR = 1u << 16,
    PS_TEXP = 1u << 17,
    PS_PLTT = 1u << 18,
    PS_VP = 1u << 19,
    PS_COLOR = 1u << 20,
    /* BEGIN/END wrote the live polygon attribute and primitive assembly
     * state (the attribute transition is a side effect, not just a field). */
    PS_BEGIN = 1u << 21,
};

typedef struct dl_state {
    uint32_t mask, commands;
    uint32_t split;      /* words covered: up to the last packed command word */
    uint32_t first_tail; /* first event after the split */
    int mode;
    kj_g3_mtx proj, pos, vec, tex;
    int32_t light_dir[4][3], light_half[4][3];
    uint16_t light_color[4];
    uint16_t diffuse, ambient, specular, emission, color;
    bool use_shininess;
    uint32_t shininess[32];
    uint32_t attr_pending, tex_param, tex_pltt, viewport;
    /* PS_BEGIN: the live attribute after BEGIN's pending transition, and
     * the primitive state the following blocks assemble with. */
    uint32_t attr;
    int primitive;
    uint32_t prim_count;
    uint32_t strip_parity;
    bool in_begin;
} dl_state;

typedef struct dl_entry {
    const uint32_t *ptr;
    uint32_t count;
    bool recorded;
    bool fixed_clip;      /* no matrix command inside: one clip matrix for all blocks */
    int16_t lo[3], hi[3]; /* bounds of every retained block */
    bool never;           /* proven unrecordable for this content */
    bool command_plan;    /* events contain decoded commands, not baked vertex blocks */
    bool vertex_plan;
    int16_t coord_key[3];
    int16_t (*coords)[3];
    uint32_t ncoords, cap_coords;
    bool needs_light; /* seen lighting its normals: key on lighting state */
    /* GPU lighting: a lit list that cannot bake (it relights under its own
     * matrix changes or shares strip vertices) or whose lighting key keeps
     * changing (animated vector matrix) runs as a live vertex plan lit on
     * the PICA. Churned lists retry baking every 64 pictures. */
    bool gpu_lit, gpu_churn;
    uint8_t key_misses;
    /* Texgen bake: per-vertex texgen sources (xyz + mode) captured at
     * record time, so baked replay can regenerate texcoords from the
     * current texture matrix instead of rebaking when only the matrix
     * changed. Present only on texgen entries whose recording captured a
     * source for every vertex. */
    int32_t (*texsrc)[6];
    uint32_t cap_texsrc;
    bool texgen_baked;
#ifndef HGSS_PROFILE_OFF
    uint32_t reject_mask; /* persistent reason for never, even in later windows */
#endif
    /* Dependencies for entry active/pending light enables (two bits).
     * A lit NORMAL overwrites colour; an unlit NORMAL leaves it inherited. */
    uint32_t reads[4];
    uint32_t *words;
    uint32_t *layout; /* command-word offsets in words (see dl_layout_plan) */
    uint32_t nlayout, cap_layout;
    dl_key key;
    bool lit, texgen;
    dl_exit exit;
    uint32_t *events;
    uint32_t nevents;
    dl_block *blocks;
    uint32_t nblocks;
    dl_import *imports;
    uint32_t nimports;
    kj_g3_vertex *verts;
    uint32_t nverts;
    uint16_t *idx;
    uint32_t nidx;
    /* storage kept across re-recordings */
    uint32_t cap_events, cap_blocks, cap_imports, cap_verts, cap_idx;
    uint32_t last_frame;
    uint32_t trust_epoch; /* see kj_g3_dl_trust.h; 0: compare in full */
    uint32_t trust_probe; /* next word the spot check reads */
    uint32_t recording;   /* unique to this content of verts (kj_g3_vertex_reuse.h) */
    dl_state *snap;       /* pure state list: final state; mixed list: leading state run */
    /* Vertex list: end state captured at the end of a replay that already
     * executed the list wholly outside the view. Separate from snap so a
     * list alternating visible/culled keeps both. */
    dl_state *cull_snap;
} dl_entry;

/* The store is the only owner of the bump arena relationship. These mirror
 * the arena's contracts exactly; callers keep their existing capacities. */
void *kj_g3_dl_store_alloc(uint32_t bytes);
bool kj_g3_dl_store_reserve(void **ptr, uint32_t *cap, uint32_t need, uint32_t elem);
uint32_t kj_g3_dl_store_used(void);

/* Identity + word-count lookup, first empty slot in the probe sequence, then
 * deterministic eight-probe LRU replacement. With 1024 slots the eight probes
 * always find a slot, so the result is never NULL; the caller's NULL fallback
 * is retained only as a defensive branch. */
dl_entry *kj_g3_dl_store_lookup(const uint32_t *ptr, uint32_t count);
/* Wholesale cache flush: clears entries and rewinds the bump arena. */
void kj_g3_dl_store_reset(void);
/* Arena release plus entry clear; the live engine clears borrowed buffers. */
void kj_g3_dl_store_shutdown(void);
/* Flush count: read and reset are separate so diagnostics can capture the
 * whole window before zeroing it. */
uint32_t kj_g3_dl_store_flushes(void);
void kj_g3_dl_store_reset_flushes(void);

#endif
