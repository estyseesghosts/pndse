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
 * swaps buffers, straddles a call boundary, or shares vertices between
 * blocks (skinned strips).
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
static uint32_t
    s_dl_why[6]; /* batch-in-block, shared-verts, straddle/drops, lit+matrix, swap, open-prim */

/* Mark the recording uncacheable and attribute the reason. The counters are
 * profile-only; the bad flag is always set. */
static void note_block_reject(unsigned reason) {
    s_rec.bad = true;
#ifndef HGSS_PROFILE_OFF
    ++s_dl_why[reason];
#endif
}

/* Close the vertex block in progress (if it produced anything). */
static void rec_close_block(void) {
    frame_buf *fb = &s_buf[s_build];
    const uint32_t v1 = fb->frame.vert_count, i1 = fb->frame.index_count;

    if (v1 == s_rec.block_v0 && i1 == s_rec.block_i0) {
        return;
    }
    const uint32_t opened = fb->frame.batch_count - s_rec.block_b0;
    if (opened > 1u ||
        (opened == 1u && fb->batches[fb->frame.batch_count - 1].first_index != s_rec.block_i0) ||
        s_rec.nevents >= DL_MAX_EVENTS || s_rec.nblocks >= DL_MAX_EVENTS) {
        note_block_reject(0); /* batches changed inside the block, or too many events */
    }
    for (uint32_t i = s_rec.block_i0; i < i1 && !s_rec.bad; ++i) {
        if (fb->indices[i] < s_rec.block_v0) {
            note_block_reject(1); /* shares vertices with an earlier block */
        }
    }
    if (!s_rec.bad) {
        dl_block *b = &s_rec.blocks[s_rec.nblocks];
        b->first_vert = s_rec.block_v0 - s_rec.v0;
        b->nverts = v1 - s_rec.block_v0;
        b->first_idx = s_rec.block_i0 - s_rec.i0;
        b->nidx = i1 - s_rec.block_i0;
        for (unsigned c = 0; c < 3; ++c) {
            b->lo[c] = INT16_MAX;
            b->hi[c] = INT16_MIN;
        }
        for (uint32_t v = s_rec.block_v0; v < v1; ++v) {
            const int16_t *pos = &fb->verts[v].x;
            for (unsigned c = 0; c < 3; ++c) {
                if (pos[c] < b->lo[c]) {
                    b->lo[c] = pos[c];
                }
                if (pos[c] > b->hi[c]) {
                    b->hi[c] = pos[c];
                }
            }
        }
        s_rec.events[s_rec.nevents++] = DL_EV_BLOCK | s_rec.nblocks++;
    }
}

static void rec_open_block(void) {
    frame_buf *fb = &s_buf[s_build];
    s_rec.block_v0 = fb->frame.vert_count;
    s_rec.block_i0 = fb->frame.index_count;
    s_rec.block_b0 = fb->frame.batch_count;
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
