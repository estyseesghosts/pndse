/*
 * kj_g3_slice_internal.h: materialized replay-slice cache for the single-block
 * append path.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The table is
 * file-static state so no hashed display-list or batch struct grows; entries
 * are populated from the frame buffer after the ordinary loop runs, which
 * makes the cached bytes structurally identical to live materialization.
 *
 * 16 direct-mapped slots keyed by a hash of the entry's retained words pointer,
 * 512 vertices (16 bytes each) and 1536 uint16 indices per slot: roughly
 * 11.7 KiB per slot, 187 KiB static. Oversize appends fall back with a miss
 * reason rather than truncating. A whole-list arena flush invalidates the
 * table because retained words pointers can be reused after a reset.
 */
#ifndef KJ_G3_SLICE_INTERNAL_H
#define KJ_G3_SLICE_INTERNAL_H

#include "kj_g3_key_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define KJ_G3_SLICE_SLOTS 16u
#define KJ_G3_SLICE_MAX_VERTS 512u
#define KJ_G3_SLICE_MAX_INDICES 1536u

typedef struct kj_g3_slice {
    const uint32_t *words; /* retained e->words; NULL when the slot is unused */
    uint32_t recording;    /* e->recording: changes on every re-recording */
    uint32_t block;        /* b - e->blocks: blocks share one words pointer */
    dl_key key;            /* key prefix of length key_bytes, zero-padded */
    uint16_t key_bytes;
    uint16_t nverts;
    uint16_t nidx;
    uint32_t reads;
    uint32_t gid;
    uint32_t palette_slot;
    uint32_t v0;
    uint32_t index_count;
    uint8_t lit;
    uint8_t texgen;
    uint8_t capture_scene;
    uint8_t in_begin;
    uint8_t no_imports;
    uint8_t present;   /* reuse already placed these vertices on the miss */
    uint8_t known;     /* key tuple recorded (single-block or run readiness) */
    uint8_t has_slice; /* verts/indices payload copied from fb (single-block only) */
    kj_g3_vertex verts[KJ_G3_SLICE_MAX_VERTS];
    uint16_t indices[KJ_G3_SLICE_MAX_INDICES];
} kj_g3_slice;

_Static_assert(sizeof(kj_g3_vertex) == 16u, "slice vertex byte accounting assumes 16 bytes");

static kj_g3_slice s_slices[KJ_G3_SLICE_SLOTS];

/* The words pointer alone would map every block of an entry to one slot,
 * so consecutive blocks evict each other. Fold the block identity and append
 * position in while keeping the pointer as the primary hash input. */
static unsigned slice_slot_index(const uint32_t *words, uint32_t block, uint32_t recording,
                                 uint32_t v0, uint32_t index_count) {
    uint32_t h = (uint32_t)((uintptr_t)words >> 2) ^ (block * 0x9e3779b1u) ^
                 (recording * 0x85ebca6bu) ^ (v0 * 0xc2b2ae35u) ^ (index_count * 0x27d4eb2fu);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h & (KJ_G3_SLICE_SLOTS - 1u);
}

/* Same entry-key footprint as the replay gate's dl_key_diff: dl_key_size
 * covers exactly the prefix whose fields that comparison reads. */
static size_t slice_key_bytes(const dl_entry *e, uint32_t *reads_out) {
    const unsigned entry_lights = ((s_attr & 0xFu) != 0) | (((s_attr_pending & 0xFu) != 0) << 1);
    const uint32_t reads = e->reads[entry_lights];
    if (reads_out != NULL) {
        *reads_out = reads;
    }
    return dl_key_size(e->lit, e->texgen, reads);
}

static bool slice_key_same(const kj_g3_slice *s, const dl_entry *e, uint32_t block, uint32_t gid,
                           uint32_t palette_slot, uint32_t reads, size_t key_bytes, bool present) {
    if (s->words != e->words || s->recording != e->recording || s->block != block ||
        s->key_bytes != key_bytes || s->reads != reads || s->gid != gid ||
        s->palette_slot != palette_slot || (bool)s->lit != e->lit || (bool)s->texgen != e->texgen ||
        (bool)s->capture_scene != s_capture_scene || (bool)s->in_begin != e->exit.in_begin ||
        (bool)s->present != present || s->no_imports == 0) {
        return false;
    }
    return memcmp(&s->key, &e->key, key_bytes) == 0;
}

/* Copy only the key prefix that dl_make_key initialized. The payload flag is
 * true for the single-block path, false for run-block readiness metadata. */
static void slice_record(kj_g3_slice *s, const dl_entry *e, const frame_buf *fb, uint32_t v0,
                         uint32_t index_count, uint32_t gid, uint32_t palette_slot, uint32_t reads,
                         size_t key_bytes, uint32_t nverts, uint32_t nidx, bool payload,
                         bool present, uint32_t block) {
    s->words = e->words;
    s->recording = e->recording;
    s->block = block;
    memset(&s->key, 0, sizeof(s->key));
    memcpy(&s->key, &e->key, key_bytes);
    s->key_bytes = (uint16_t)key_bytes;
    s->nverts = (uint16_t)nverts;
    s->nidx = (uint16_t)nidx;
    s->reads = reads;
    s->gid = gid;
    s->palette_slot = palette_slot;
    s->v0 = v0;
    s->index_count = index_count;
    s->lit = (uint8_t)e->lit;
    s->texgen = (uint8_t)e->texgen;
    s->capture_scene = (uint8_t)s_capture_scene;
    s->in_begin = (uint8_t)e->exit.in_begin;
    s->no_imports = 1;
    s->present = (uint8_t)present;
    s->known = 1;
    if (payload) {
        if (s_capture_scene && !present) {
            memcpy(s->verts, &fb->verts[v0], nverts * sizeof(kj_g3_vertex));
        }
        memcpy(s->indices, &fb->indices[index_count], nidx * sizeof(uint16_t));
        s->has_slice = 1;
    } else {
        s->has_slice = 0;
    }
}

static void slice_cache_invalidate(void) {
    for (unsigned i = 0; i < KJ_G3_SLICE_SLOTS; ++i) {
        s_slices[i].words = NULL;
        s_slices[i].recording = 0;
        s_slices[i].block = 0;
        s_slices[i].known = 0;
        s_slices[i].has_slice = 0;
    }
}

#endif