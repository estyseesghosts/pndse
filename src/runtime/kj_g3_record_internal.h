/*
 * kj_g3_record_internal.h: display-list recording, entry-state scanning and the
 * command-word layout check.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_RECORD_INTERNAL_H
#define KJ_G3_RECORD_INTERNAL_H

#include "kj_g3_decode_internal.h"

/* ------------------------------------------------- retained display lists */

/* Retained replay stays in this translation unit on purpose: it reads and
 * writes the live DS command/geometry state on every decoded block, and a
 * cross-TU boundary would add calls to the measured hot path without O3DS
 * evidence that the cost is neutral. Pure matrix support lives in
 * kj_g3_matrix.c; the arena and cache entries are owned by
 * kj_g3_dl_store.c, and cold report formatting by kj_g3_diag.c. */

/*
 * Retained display lists (OPT-003), event replay.
 *
 * NNS DMAs each model's command lists every frame; static scenery sends the
 * same words with the same entry state. A list is recorded once as a
 * sequence of events:
 *   STATE  a command that is not vertex data (matrix, material, BEGIN/END,
 *          tests, viewport): re-executed on replay -- cheap, and it keeps
 *          matrices, batches and game-visible results live;
 *   BLOCK  the vertices and triangle indices a run of vertex-data commands
 *          (COLOR, NORMAL, TEXCOORD, VTX_*) produced: appended on replay
 *          with the current clip matrix's palette slot.
 * Replay requires an exact word comparison with the recorded list and an
 * identical entry state (every input vertex data reads). A list whose
 * vertex data depends on matrices (lit normals, normal/vertex texgen) and
 * that changes matrices itself is never recorded, nor is anything that
 * swaps buffers or straddles a call boundary. Blocks that share vertices
 * along a strip are grouped into a run; when the run's palette exceeds one
 * batch, the live path's boundary copies are recorded as imports and the
 * run replays across ordered batch segments.
 */

/* Entry types, slot constants, and the storage contract live in the private
 * kj_g3_dl_internal.h boundary; kj_g3_dl_store.c owns the entry array and its
 * replacement policy. Live recording state stays here. */

/* All recordings live in one bump arena, flushed wholesale when full: no
 * per-list heap traffic (thousands of small malloc/free pairs a frame), and
 * no per-entry ownership to get wrong. The store module owns the arena
 * relationship; this file only borrows its allocations. */
static void *dl_alloc(uint32_t n) {
    return kj_g3_dl_store_alloc(n);
}

static void dl_flush_all(void) {
    kj_g3_dl_store_reset();
}

void kj_g3_shutdown(void) {
    /* G3-owned storage only: the display-list arena and cache entries. The
     * two vertex/index buffer pairs are allocated and owned by the renderer
     * (kj_g3_storage) and are only borrowed here, so clear the borrow rather
     * than free it. */
    kj_g3_dl_store_shutdown();
    for (int i = 0; i < 2; ++i) {
        s_buf[i].verts = NULL;
        s_buf[i].indices = NULL;
    }
}
static uint32_t s_dl_hits, s_dl_misses, s_dl_uncacheable;
#ifndef HGSS_PROFILE_OFF
static uint32_t s_dl_plan_calls, s_dl_plan_words;
#endif
/* Coverage index constants are shared with the diagnostics formatter through
 * kj_g3_diag_internal.h; the counters themselves stay here. */
static uint32_t s_dl_cov[DLC_COUNT];
static uint32_t s_dl_why[8]; /* batch-in-block, shared-verts, straddle/drops, lit+matrix, swap,
                                open-prim, import-source, import-palette */

/* Mark the recording uncacheable and attribute the reason. The counters are
 * profile-only; the bad flag is always set. */
static void note_block_reject(unsigned reason) {
    s_rec.bad = true;
#ifndef HGSS_PROFILE_OFF
    ++s_dl_why[reason];
#endif
}

static uint16_t rec_run_root(uint16_t block) {
    uint16_t root = block;
    while (s_rec.run_parent[root] != root) {
        root = s_rec.run_parent[root];
    }
    while (s_rec.run_parent[block] != block) {
        const uint16_t next = s_rec.run_parent[block];
        s_rec.run_parent[block] = root;
        block = next;
    }
    return root;
}

/* The recorded block whose vertex range contains list-relative `rel`. */
static int rec_block_for_vertex(uint32_t rel) {
    uint32_t lo = 0, hi = s_rec.nblocks;

    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2u;
        const dl_block *b = &s_rec.blocks[mid];
        if (b->first_vert + b->nverts <= rel) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    if (lo < s_rec.nblocks) {
        const dl_block *b = &s_rec.blocks[lo];
        if (rel >= b->first_vert && rel < b->first_vert + b->nverts) {
            return (int)lo;
        }
    }
    return -1;
}

/* Recording only: how many palette slots a primitive group can need. A
 * list whose state changes between vertices of an open primitive can have
 * connected strips that span blocks, so its groups must start with room for
 * up to ten matrices; other lists return 0 and are untouched. */
static uint32_t rec_palette_need(const uint32_t *words, size_t count) {
    size_t i = 0;
    bool in_begin = false, seen_vertex = false, risky = false;
    uint32_t cur = 0, need = 0;

    while (i < count) {
        uint32_t cmds = words[i++];
        for (unsigned k = 0; k < 4; ++k, cmds >>= 8) {
            const unsigned op = cmds & 0xFFu;
            const size_t params = s_param_count[op];
            if (params > count - i) {
                return 0;
            }
            i += params;
            if (op == 0) {
                continue;
            }
            if (op == 0x40) {
                in_begin = true;
                seen_vertex = false;
                cur = 1u;
            } else if (op == 0x41) {
                if (in_begin && cur > need) {
                    need = cur;
                }
                in_begin = false;
                seen_vertex = false;
            } else if (op >= 0x20 && op <= 0x28) {
                if (in_begin) {
                    seen_vertex = true;
                }
            } else if (in_begin) {
                if (seen_vertex) {
                    risky = true;
                }
                if (op >= 0x10 && op <= 0x1C && cur < 10u) {
                    ++cur;
                }
            }
        }
    }
    if (in_begin && cur > need) {
        need = cur;
    }
    return risky ? need : 0u;
}

/* Encode a block or source vertex's palette identity: stack slot (0..31,
 * 63 for none) plus the entry-clip aliasing bit, matching rec_finalize_runs'
 * historical (gid, slot, entry-flag) key. */
#define REC_SLOT_NONE 0x3Fu
#define REC_SLOT_ENTRY 0x80u

static uint8_t rec_slot_flag(uint8_t slot, bool entry_clip) {
    const uint8_t code = slot == 0xFFu ? REC_SLOT_NONE : (uint8_t)(slot & 0x1Fu);
    return (uint8_t)(code | (entry_clip ? REC_SLOT_ENTRY : 0u));
}

static bool rec_seg_add(uint16_t gid, uint8_t flag, uint16_t *gids, uint8_t *flags, uint32_t *count,
                        uint32_t cap) {
    for (uint32_t j = 0; j < *count; ++j) {
        if (gids[j] == gid && flags[j] == flag) {
            return true;
        }
    }
    if (*count >= cap) {
        return false;
    }
    gids[*count] = gid;
    flags[*count] = flag;
    ++*count;
    return true;
}

static uint32_t rec_batch_cap(const frame_buf *fb, uint16_t batch) {
    if (batch >= fb->frame.batch_count) {
        return 0;
    }
    return (fb->batches[batch].flags & KJ_G3_BATCH_LIT) ? KJ_G3_LIT_PALETTE : KJ_G3_PALETTE;
}

/* Validate each run once after decoding. A run's blocks are grouped into
 * ordered batch segments; every segment and its imported matrices must fit
 * that segment's batch palette. Two stack slots holding the same matrix now
 * may differ in a later picture, so they count separately. So does the
 * pre-list clip from every restored stack slot, because a slot cached before
 * the list can make them share an id now yet split when replayed in another
 * frame position. */
static void rec_finalize_runs(void) {
    frame_buf *fb = &s_buf[s_build];

    for (uint32_t b = 0; b < s_rec.nblocks; ++b) {
        dl_block *bl = &s_rec.blocks[b];
        if (s_rec.run_parent[b] != b) {
            bl->run_blocks = 0;
            bl->run_matrices = 0;
            bl->run_batches = 0;
            bl->run_palette = 0;
            continue;
        }
        const uint32_t end = s_rec.run_end[b];
        const uint32_t len = end - b + 1u;
        if (len == 1u) {
            if (bl->nimports != 0) {
                note_block_reject(6);
                return;
            }
            bl->run_blocks = 1;
            bl->run_matrices = 1;
            bl->run_batches = 1;
            bl->run_palette = 1;
            bl->batch_seq = 0;
            bl->segment_need = 1;
            continue;
        }
        uint32_t seg = 0;
        uint32_t prev_batch = s_rec.block_batch[b];
        for (uint32_t i = b; i <= end; ++i) {
            if (i > b && s_rec.block_batch[i] != prev_batch) {
                if (s_rec.block_batch[i] < prev_batch) {
                    note_block_reject(7);
                    return;
                }
                prev_batch = s_rec.block_batch[i];
                ++seg;
            }
            s_rec.blocks[i].batch_seq = (uint16_t)seg;
            s_rec.blocks[i].segment_need = 0;
        }
        const uint32_t run_batches = seg + 1u;
        if (run_batches > KJ_G3_MAX_BATCHES) {
            note_block_reject(7);
            return;
        }
        for (uint32_t i = b; i <= end; ++i) {
            dl_block *bi = &s_rec.blocks[i];
            for (uint32_t k = 0; k < bi->nimports; ++k) {
                dl_import *imp = &s_rec.imports[bi->first_import + k];
                if (imp->source_block < b || imp->source_block > end) {
                    note_block_reject(6);
                    return;
                }
                const uint16_t src_seg = s_rec.blocks[imp->source_block].batch_seq;
                if (src_seg >= bi->batch_seq) {
                    note_block_reject(6);
                    return;
                }
                imp->source_seg = src_seg;
            }
        }
        uint32_t run_matrices = 0, run_palette = 0;
        uint32_t seg_first = b, segment = 0, nkeys = 0;
        uint32_t cap = rec_batch_cap(fb, s_rec.block_batch[b]);
        uint16_t gids[KJ_G3_PALETTE];
        uint8_t flags[KJ_G3_PALETTE];
        if (cap == 0) {
            note_block_reject(7);
            return;
        }
        for (uint32_t i = b; i <= end; ++i) {
            dl_block *bi = &s_rec.blocks[i];
            if (bi->batch_seq != segment) {
                s_rec.blocks[seg_first].segment_need = (uint16_t)nkeys;
                if (nkeys > run_matrices) {
                    run_matrices = nkeys;
                }
                run_palette += nkeys;
                segment = bi->batch_seq;
                seg_first = i;
                nkeys = 0;
                cap = rec_batch_cap(fb, s_rec.block_batch[i]);
                if (cap == 0) {
                    note_block_reject(7);
                    return;
                }
            }
            const uint16_t mtx = s_rec.block_mtx[i];
            const uint16_t gid = mtx & 0x7fffu;
            const uint8_t flag = rec_slot_flag(s_rec.block_slot[i], (mtx & 0x8000u) != 0u);
            if (!rec_seg_add(gid, flag, gids, flags, &nkeys, cap)) {
                note_block_reject(7);
                return;
            }
            for (uint32_t k = 0; k < bi->nimports; ++k) {
                const dl_import *imp = &s_rec.imports[bi->first_import + k];
                if (!rec_seg_add(imp->matrix_gid, imp->slot_flag, gids, flags, &nkeys, cap)) {
                    note_block_reject(7);
                    return;
                }
            }
        }
        s_rec.blocks[seg_first].segment_need = (uint16_t)nkeys;
        if (nkeys > run_matrices) {
            run_matrices = nkeys;
        }
        run_palette += nkeys;
        if (run_palette > UINT16_MAX) {
            note_block_reject(7);
            return;
        }
        s_rec.blocks[b].run_blocks = (uint16_t)len;
        s_rec.blocks[b].run_matrices = (uint16_t)run_matrices;
        s_rec.blocks[b].run_batches = (uint16_t)run_batches;
        s_rec.blocks[b].run_palette = (uint16_t)run_palette;
    }
}

static const dl_import *rec_block_import(uint32_t block, uint32_t dest_off) {
    const dl_block *bl = &s_rec.blocks[block];
    for (uint32_t k = 0; k < bl->nimports; ++k) {
        const dl_import *imp = &s_rec.imports[bl->first_import + k];
        if (imp->dest_vert == dest_off) {
            return imp;
        }
        if (imp->dest_vert > dest_off) {
            break;
        }
    }
    return NULL;
}

/* Close the vertex block in progress (if it produced anything). */
static void rec_close_block(void) {
    frame_buf *fb = &s_buf[s_build];
    const uint32_t v1 = fb->frame.vert_count, i1 = fb->frame.index_count;

    if (s_rec.import_source_bad) {
        s_rec.import_source_bad = false;
        note_block_reject(6);
    }
    if (s_rec.import_overflow) {
        s_rec.import_overflow = false;
        note_block_reject(7);
    }
    if (v1 == s_rec.block_v0 && i1 == s_rec.block_i0) {
        return;
    }
    if (s_rec.bad) {
        return;
    }
    const uint32_t opened = fb->frame.batch_count - s_rec.block_b0;
    const bool batches_changed =
        opened > 1u ||
        (opened == 1u && fb->batches[fb->frame.batch_count - 1u].first_index != s_rec.block_i0);
    if (batches_changed || s_rec.nevents >= DL_MAX_EVENTS || s_rec.nblocks >= DL_MAX_EVENTS) {
        note_block_reject(0); /* batches changed inside the block, or too many events */
    }
    if (!s_rec.bad && (v1 <= s_rec.block_v0 || fb->frame.batch_count == 0u)) {
        note_block_reject(1);
    }
    if (s_rec.bad) {
        return;
    }
    const uint32_t b = s_rec.nblocks;
    const uint32_t batch = opened == 1u ? s_rec.block_b0 : fb->frame.batch_count - 1u;
    const uint32_t imp0 = s_rec.block_import0, imp1 = s_rec.nimports;
    const uint32_t block_first = s_rec.block_v0 - s_rec.v0;
    const uint32_t block_nverts = v1 - s_rec.block_v0;
    const uint32_t gid = fb->vert_gmtx[s_rec.block_v0];
    uint32_t earliest = UINT32_MAX;

    for (uint32_t k = imp0; k < imp1; ++k) {
        dl_import *imp = &s_rec.imports[k];
        const uint32_t dest = imp->dest_vert;
        const uint32_t srel = imp->source_vert;
        if (dest >= block_nverts || srel >= block_first ||
            (k > imp0 && dest <= s_rec.imports[k - 1u].dest_vert)) {
            note_block_reject(6); /* import outside the block or not ordered */
            return;
        }
        const int sbi = rec_block_for_vertex(srel);
        if (sbi < 0 || (uint32_t)sbi >= b) {
            note_block_reject(6); /* source must be in an earlier block */
            return;
        }
        const dl_block *src_bl = &s_rec.blocks[sbi];
        if (s_rec.block_batch[sbi] >= batch) {
            note_block_reject(6); /* source must come from an earlier batch */
            return;
        }
        const uint32_t src_abs = s_rec.v0 + srel;
        if (fb->vert_gmtx[src_abs] != imp->matrix_gid ||
            fb->vert_gmtx[s_rec.block_v0 + dest] != imp->matrix_gid) {
            note_block_reject(6);
            return;
        }
        const uint32_t src_off = srel - src_bl->first_vert;
        if (src_off >= src_bl->nverts) {
            note_block_reject(6);
            return;
        }
        const dl_import *src_imp = rec_block_import((uint32_t)sbi, src_off);
        if (src_imp != NULL) {
            if (src_imp->matrix_gid != imp->matrix_gid) {
                note_block_reject(6);
                return;
            }
            imp->slot_flag = src_imp->slot_flag;
        } else {
            const uint16_t mtx = s_rec.block_mtx[sbi];
            if ((mtx & 0x7fffu) != imp->matrix_gid) {
                note_block_reject(6);
                return;
            }
            imp->slot_flag = rec_slot_flag(s_rec.block_slot[sbi], (mtx & 0x8000u) != 0u);
        }
        imp->source_block = (uint16_t)sbi;
        if ((uint32_t)sbi < earliest) {
            earliest = (uint32_t)sbi;
        }
    }
    {
        uint32_t j = imp0;
        for (uint32_t off = 0; off < block_nverts; ++off) {
            if (j < imp1 && s_rec.imports[j].dest_vert == off) {
                if (fb->vert_gmtx[s_rec.block_v0 + off] != s_rec.imports[j].matrix_gid) {
                    note_block_reject(6);
                    return;
                }
                ++j;
            } else if (fb->vert_gmtx[s_rec.block_v0 + off] != gid) {
                note_block_reject(6); /* vertex carries a matrix not recorded as an import */
                return;
            }
        }
        if (j != imp1) {
            note_block_reject(6);
            return;
        }
    }
    for (uint32_t i = s_rec.block_i0; i < i1; ++i) {
        const uint32_t abs = fb->indices[i];
        if (abs < s_rec.v0) {
            note_block_reject(1); /* shares vertices with a previous list/frame */
            return;
        } else if (abs < s_rec.block_v0) {
            const int bi = rec_block_for_vertex(abs - s_rec.v0);
            if (bi < 0) {
                note_block_reject(1);
                return;
            } else if ((uint32_t)bi < earliest) {
                earliest = (uint32_t)bi;
            }
        }
    }
    dl_block *bl = &s_rec.blocks[b];
    bl->first_vert = block_first;
    bl->nverts = block_nverts;
    bl->first_idx = s_rec.block_i0 - s_rec.i0;
    bl->nidx = i1 - s_rec.block_i0;
    bl->run_blocks = 0;
    bl->run_matrices = 0;
    bl->run_batches = 0;
    bl->run_palette = 0;
    bl->first_import = (uint16_t)imp0;
    bl->nimports = (uint16_t)(imp1 - imp0);
    bl->batch_seq = 0;
    bl->segment_need = 0;
    for (unsigned c = 0; c < 3; ++c) {
        bl->lo[c] = INT16_MAX;
        bl->hi[c] = INT16_MIN;
    }
    for (uint32_t v = s_rec.block_v0; v < v1; ++v) {
        const int16_t *pos = &fb->verts[v].x;
        for (unsigned c = 0; c < 3; ++c) {
            if (pos[c] < bl->lo[c]) {
                bl->lo[c] = pos[c];
            }
            if (pos[c] > bl->hi[c]) {
                bl->hi[c] = pos[c];
            }
        }
    }
    s_rec.block_batch[b] = (uint16_t)batch;
    s_rec.block_mtx[b] = (uint16_t)gid | (s_clip_version == s_rec.entry_clipver ? 0x8000u : 0u);
    s_rec.block_slot[b] = s_pos_slot == NO_SLOT ? 0xFFu : (uint8_t)s_pos_slot;
    s_rec.run_parent[b] = (uint16_t)b;
    s_rec.run_end[b] = (uint16_t)b;
    if (earliest != UINT32_MAX) {
        const uint32_t start = rec_run_root((uint16_t)earliest);
        uint32_t r = (uint32_t)s_rec.run_end[start] + 1u;
        while (r < b) {
            const uint32_t end = s_rec.run_end[r];
            s_rec.run_parent[r] = (uint16_t)start;
            s_rec.run_end[start] = (uint16_t)end;
            r = end + 1u;
        }
        s_rec.run_parent[b] = (uint16_t)start;
        s_rec.run_end[start] = (uint16_t)b;
    }
    s_rec.events[s_rec.nevents++] = DL_EV_BLOCK | b;
    ++s_rec.nblocks;
}

static void rec_open_block(void) {
    frame_buf *fb = &s_buf[s_build];
    s_rec.block_v0 = fb->frame.vert_count;
    s_rec.block_i0 = fb->frame.index_count;
    s_rec.block_b0 = fb->frame.batch_count;
    s_rec.block_import0 = s_rec.nimports;
}

/* Called by decode_words before each command while recording. */
static void rec_command(unsigned op, const uint32_t *p) {
    if (op >= 0x20 && op <= 0x28) {
        if (op == 0x21 && (s_attr & 0xFu)) {
            s_rec.vecdep = true;
        }
        if ((s_tex_param >> 30) >= 2u) {
            s_rec.vecdep = true;
        }
        if (s_rec.nblocks == 0 && s_rec.nevents == 0) {
            /* first vertex-data command opens the first block lazily */
        }
        return;
    }
    if (op == 0x50) {
        note_block_reject(4);
    }
    if (op >= 0x10 && op <= 0x1C) {
        s_rec.has_matrix = true;
    }
    /* a state command ends the current block; the block after it starts
     * once this command has run (its effect on batches belongs to it) */
    rec_close_block();
    if (s_rec.nevents >= DL_MAX_EVENTS) {
        s_rec.bad = true;
        return;
    }
    s_rec.events[s_rec.nevents++] = (uint32_t)(p - s_rec.base) | ((uint32_t)op << 20);
}

/* Replay rebases an open primitive's retained vertices by subtracting the
 * last appended block's first_vert before adding that block's replay v0.
 * A primitive whose needed vertices sit in an earlier block wraps that
 * subtraction, so only lists whose open-primitive vertices all lie in the
 * final block are cacheable. */
static bool rec_open_prim_rebasable(const dl_exit *x) {
    if (!x->in_begin || s_rec.nblocks == 0u) {
        return true;
    }
    const uint32_t base = s_rec.blocks[s_rec.nblocks - 1u].first_vert;
    unsigned need = 0;
    switch (x->primitive) {
    case 0:
        need = x->prim_count % 3u;
        break;
    case 1:
        need = x->prim_count % 4u;
        break;
    case 2:
        need = x->prim_count < 2u ? x->prim_count : 2u;
        break;
    default:
        need = x->prim_count < 3u ? x->prim_count : 3u;
        break;
    }
    for (unsigned i = 0; i < need; ++i) {
        if (x->prim_rel[i] < base) {
            return false;
        }
    }
    return true;
}

/* Which entry inputs a list reads before it writes them (scan in order). */
#define DL_READS_COLOR 1u
#define DL_READS_COORD 2u
#define DL_READS_TEXCOORD 4u
#define DL_READS_TEXM 8u
#define DL_HAS_VERTEX_DATA 16u /* any COLOR/NORMAL/TEXCOORD/VTX command */
#define DL_HAS_NORMAL 32u

static uint32_t dl_entry_reads(const uint32_t *w, size_t n, unsigned lights) {
    uint32_t reads = 0, written = 0;
    bool lit = (lights & 1u) != 0, pending_lit = (lights & 2u) != 0;
    size_t i = 0;
    while (i < n) {
        uint32_t cmds = w[i++];
        for (int k = 0; k < 4; ++k, cmds >>= 8) {
            const unsigned op = cmds & 0xFF;
            const size_t params = s_param_count[op];
            if (params > n - i) {
                return DL_READS_COLOR | DL_READS_COORD | DL_READS_TEXCOORD | DL_READS_TEXM |
                       DL_HAS_VERTEX_DATA;
            }
            if (op >= 0x20 && op <= 0x28) {
                reads |= DL_HAS_VERTEX_DATA;
            }
            switch (op) {
            case 0x20:
                written |= DL_READS_COLOR;
                break;
            case 0x21:
                reads |= DL_HAS_NORMAL;
                if (lit) {
                    written |= DL_READS_COLOR;
                }
                break;
            case 0x29:
                pending_lit = (w[i] & 0xFu) != 0;
                break;
            case 0x40:
                lit = pending_lit;
                break;
            case 0x22:
                written |= DL_READS_TEXCOORD;
                break;
            case 0x23:
            case 0x24:
                reads |= ~written & (DL_READS_COLOR | DL_READS_TEXCOORD);
                written |= DL_READS_COORD;
                break;
            case 0x25:
            case 0x26:
            case 0x27:
            case 0x28:
                reads |= ~written & (DL_READS_COLOR | DL_READS_TEXCOORD | DL_READS_COORD);
                written |= DL_READS_COORD;
                break;
            case 0x2A:
            case 0x10:
            case 0x11:
            case 0x12:
            case 0x13:
            case 0x14:
            case 0x15:
            case 0x16:
            case 0x17:
            case 0x18:
            case 0x19:
            case 0x1A:
            case 0x1B:
            case 0x1C:
                reads |= DL_READS_TEXM; /* texgen or texture matrix may change inside */
                break;
            default:
                break;
            }
            i += params;
        }
    }
    return reads;
}

static void dl_set_reads(dl_entry *e, const uint32_t *words, size_t count) {
    for (unsigned lights = 0; lights < 4; ++lights) {
        e->reads[lights] = dl_entry_reads(words, count, lights);
    }
}

/* Compile the packed command-word offsets once per content change. Goldenrod
 * idle validates a state list ~41 times a frame on CITnLO (LOTUS, 2026-11-23),
 * so validation must not re-walk parameter counts; it compares only the
 * command words against the retained copy (issue #30). */
static void dl_layout_plan(dl_entry *e, const uint32_t *words, size_t count) {
    /* Called only with count <= 0xFFFFF from fifo_words_impl, so n, at and
     * the word allocation size all narrow safely. */
    size_t i = 0, n = 0;
    while (i < count) {
        ++n;
        uint32_t commands = words[i++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const size_t params = s_param_count[commands & 0xFFu];
            if (params > count - i) {
                e->nlayout = 0;
                return;
            }
            i += params;
        }
    }
    if (n > e->cap_layout) {
        uint32_t *plan = dl_alloc((uint32_t)(n * sizeof(uint32_t)));
        if (plan == NULL) {
            e->nlayout = 0;
            return;
        }
        e->layout = plan;
        e->cap_layout = (uint32_t)n;
    }
    i = 0;
    uint32_t *plan = e->layout;
    while (i < count) {
        const size_t at = i;
        uint32_t commands = words[i++];
        *plan++ = (uint32_t)at;
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            i += s_param_count[commands & 0xFFu];
        }
    }
    e->nlayout = (uint32_t)n;
#ifndef HGSS_PROFILE_OFF
    ++s_dl_layout_rebuilds;
#endif
}

/* State-only replay consumes live parameters. Validate every packed opcode
 * word before using the retained event offsets, so changing camera/material
 * parameters do not force a new recording. A changed command layout falls
 * through to the ordinary full comparison/recording path. */
static bool dl_state_layout_same(const dl_entry *e, const uint32_t *words, size_t count) {
#ifndef HGSS_PROFILE_OFF
    const u64 t = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
    bool same = true;
    if (e->nlayout != 0) {
#ifndef HGSS_PROFILE_OFF
        ++s_dl_layout_checks;
        s_dl_layout_steps += e->nlayout;
#endif
        for (uint32_t i = 0; i < e->nlayout; ++i) {
            const uint32_t off = e->layout[i];
            if (words[off] != e->words[off]) {
                same = false;
                break;
            }
        }
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_dl_layout_generic;
#endif
        size_t i = 0;
        while (i < count) {
            uint32_t commands = e->words[i];
            if (commands != words[i++]) {
                same = false;
                break;
            }
            for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
                const size_t params = s_param_count[commands & 0xFFu];
                if (params > count - i) {
                    same = false;
                    break;
                }
                i += params;
            }
            if (!same) {
                break;
            }
        }
    }
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_layout += svcGetSystemTick() - t;
    }
#endif
    return same;
}

#endif
