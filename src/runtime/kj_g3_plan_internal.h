/*
 * kj_g3_plan_internal.h: replay verification, the word decode loop and the live command
 * and vertex plans.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_PLAN_INTERNAL_H
#define KJ_G3_PLAN_INTERNAL_H

#include "kj_g3_state_list_internal.h"

#ifdef KJ_DL_VERIFY
static uint32_t s_verify_logged;

/* A hit decoded live: does the live output equal what replay would copy? */
/* `regen`: a replay would compute the texture coordinates again from the
 * current matrix (dl_key_hit_regen), so the recorded ones may differ. */
static void dl_verify(const dl_entry *e, const frame_buf *fb, bool regen) {
    const uint32_t nv = fb->frame.vert_count - s_rec.v0, ni = fb->frame.index_count - s_rec.i0;
    const char *why = NULL;
    uint32_t at = 0;
    if (s_rec.bad) {
        why = "live decode no longer recordable";
    } else if (nv != e->nverts || ni != e->nidx) {
        why = "vertex/index counts";
    } else if (s_rec.nblocks != e->nblocks || s_rec.nevents != e->nevents) {
        why = "event structure";
    } else if (memcmp(s_rec.events, e->events, e->nevents * 4u) != 0) {
        why = "events";
    } else if (s_rec.nimports != e->nimports ||
               (e->nimports != 0 &&
                memcmp(s_rec.imports, e->imports, e->nimports * sizeof(dl_import)) != 0)) {
        why = "imports";
    } else if (memcmp(s_rec.blocks, e->blocks, e->nblocks * sizeof(dl_block)) != 0) {
        why = "blocks";
    } else {
        for (uint32_t i = 0; i < nv && why == NULL; ++i) {
            const uint32_t *a = (const uint32_t *)&fb->verts[s_rec.v0 + i];
            const uint32_t *b = (const uint32_t *)&e->verts[i];
            if (a[0] != b[0] || (a[1] & 0xFFFFu) != (b[1] & 0xFFFFu) || a[2] != b[2] ||
                (!regen && a[3] != b[3])) {
                why = "vertex data";
                at = i;
            }
        }
        for (uint32_t bk = 0; bk < e->nblocks && why == NULL; ++bk) {
            const dl_block *bl = &e->blocks[bk];
            for (uint32_t i = 0; i < bl->nidx; ++i) {
                const uint32_t live =
                    fb->indices[s_rec.i0 + bl->first_idx + i] - (s_rec.v0 + bl->first_vert);
                if ((uint16_t)live != e->idx[bl->first_idx + i]) {
                    why = "indices";
                    at = bk;
                    break;
                }
            }
        }
    }
    if (why != NULL) {
        if (s_verify_logged < 40) {
            ++s_verify_logged;
            NitroPort_Log(
                "[dlverify] MISMATCH %s at %lu: list %p (%lu words) nv %lu/%lu ni %lu/%lu "
                "blocks %lu/%lu events %lu/%lu",
                why, (unsigned long)at, (const void *)e->ptr, (unsigned long)e->count,
                (unsigned long)nv, (unsigned long)e->nverts, (unsigned long)ni,
                (unsigned long)e->nidx, (unsigned long)s_rec.nblocks, (unsigned long)e->nblocks,
                (unsigned long)s_rec.nevents, (unsigned long)e->nevents);
        }
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_dl_hits;
        ++s_work.verify_hits;
#endif
    }
}
#endif

static void decode_words_impl(const uint32_t *words, size_t count) {
    size_t i = 0;

    while (i < count && s_fifo_need > 0) {
        NitroPort_GxFifoWord(words[i++]);
    }
    while (i < count) {
        uint32_t cmds = words[i];
        size_t need = 0;
        for (int k = 0; k < 4; ++k) {
            need += s_param_count[(cmds >> (8 * k)) & 0xFF];
        }
        if (i + 1 + need > count) {
            s_rec.bad = true; /* (no-op unless recording) */
            while (i < count) {
                NitroPort_GxFifoWord(words[i++]);
            }
            break;
        }
        ++i;
        for (int k = 0; k < 4 && cmds != 0; ++k, cmds >>= 8) {
            const unsigned op = cmds & 0xFF;
            if (op == 0) {
                continue;
            }
#ifdef KJ_DL_CACHE
            if (s_rec.active) {
                rec_command(op, words + i);
            }
#endif
            hot_command(op, words + i);
#ifdef KJ_DL_CACHE
            if (s_rec.active && (op < 0x20 || op > 0x28)) {
                rec_open_block(); /* the next block starts after this command */
            }
#endif
            i += s_param_count[op];
        }
    }
}

static void decode_words(const uint32_t *words, size_t count) {
#ifndef HGSS_PROFILE_OFF
    const u64 t = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
    decode_words_impl(words, count);
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_decode += svcGetSystemTick() - t;
    }
#endif
}

/* Matrix-dependent lighting and shared strip vertices prevent baking a
 * mesh, not retaining its command layout. Compile a bounded plan once and
 * execute every command against live DS state. No entry-state key applies.
 * Keep exact content validation: a never-list may change between rechecks.
 * Coffeepot renderer-architecture.md: compact specialized render commands. */
static void dl_compile_commands(dl_entry *e) {
    size_t i = 0;
    uint32_t events = 0;
    while (i < e->count) {
        uint32_t commands = e->words[i++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const unsigned op = commands & 0xFFu;
            const size_t params = s_param_count[op];
            if (params > e->count - i || op == 0x50 || events >= DL_MAX_EVENTS) {
                return;
            }
            if (op != 0) {
                s_rec.events[events++] = (uint32_t)i | ((uint32_t)op << 20);
            }
            i += params;
        }
    }
    if (events == 0 || !dl_reserve((void **)&e->events, &e->cap_events, events, 4u)) {
        return;
    }
    memcpy(e->events, s_rec.events, events * 4u);
    e->nevents = events;
    e->command_plan = true;
}

static void dl_decode_never(dl_entry *e, const uint32_t *words, size_t count) {
    if (!e->command_plan || !kj_g3_dl_content_same(e, words, (uint32_t)count)) {
        decode_words(words, count);
        return;
    }
#ifdef KJ_DL_VERIFY
    /* Independently walk the packed source before executing retained
     * offsets. Matching operations/parameter addresses imply identical
     * live execution, including matrix, lighting and primitive effects. */
    size_t off = 0;
    uint32_t event = 0;
    bool valid = true;
    while (off < count && valid) {
        uint32_t commands = words[off++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const unsigned op = commands & 0xFFu;
            const size_t params = s_param_count[op];
            if (params > count - off) {
                valid = false;
                break;
            }
            if (op != 0 && (event >= e->nevents ||
                            e->events[event++] != ((uint32_t)off | ((uint32_t)op << 20)))) {
                valid = false;
                break;
            }
            off += params;
        }
    }
    if (!valid || event != e->nevents) {
        NitroPort_Log("[dlverify] MISMATCH command plan %p", (const void *)words);
        decode_words(words, count);
        return;
    }
#endif
#ifndef HGSS_PROFILE_OFF
    const u64 start = s_coarse_sample ? svcGetSystemTick() : 0;
    ++s_dl_plan_calls;
    s_dl_plan_words += (uint32_t)count;
#endif
    for (uint32_t k = 0; k < e->nevents; ++k) {
        const uint32_t ev = e->events[k];
        hot_command(ev >> 20, words + (ev & 0xFFFFFu));
    }
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_decode += svcGetSystemTick() - start;
    }
#endif
}

/* Expand position encodings once. Matrix, colour, normal, texture and test
 * commands remain live events, so skinned/lit strips need no lighting key
 * and may share vertices across any number of matrix changes. */
static void plan_coord(unsigned op, const uint32_t *p, int16_t coord[3]) {
    const uint32_t v = p[0];
    switch (op) {
    case 0x23:
        coord[0] = (int16_t)v;
        coord[1] = (int16_t)(v >> 16);
        coord[2] = (int16_t)p[1];
        break;
    case 0x24:
        for (unsigned c = 0; c < 3; ++c) {
            coord[c] = (int16_t)(sign_bits(v >> (c * 10), 10) * 64);
        }
        break;
    case 0x25:
        coord[0] = (int16_t)v;
        coord[1] = (int16_t)(v >> 16);
        break;
    case 0x26:
        coord[0] = (int16_t)v;
        coord[2] = (int16_t)(v >> 16);
        break;
    case 0x27:
        coord[1] = (int16_t)v;
        coord[2] = (int16_t)(v >> 16);
        break;
    case 0x28:
        for (unsigned c = 0; c < 3; ++c) {
            coord[c] = (int16_t)(coord[c] + sign_bits(v >> (c * 10), 10));
        }
        break;
    }
}

static bool compile_vertex_plan(dl_entry *e) {
    size_t off = 0;
    uint32_t events = 0, vertices = 0;
    while (off < e->count) {
        uint32_t commands = e->words[off++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const unsigned op = commands & 255u;
            const size_t params = s_param_count[op];
            if (params > e->count - off || op == 0x50) {
                return false;
            }
            /* e->count <= 0xFFFFF and at most four ops per word, so these
             * accumulators cannot wrap. */
            events += op != 0;
            vertices += op >= 0x23 && op <= 0x28;
            off += params;
        }
    }
    if (events > DL_MAX_PLAN_EVENTS ||
        !dl_reserve((void **)&e->events, &e->cap_events, events, 4) ||
        !dl_reserve((void **)&e->coords, &e->cap_coords, vertices + 1u, sizeof(*e->coords))) {
        return false;
    }
    int16_t coord[3];
    memcpy(coord, s_coord, sizeof(coord));
    memcpy(e->coord_key, coord, sizeof(coord));
    off = 0;
    events = vertices = 0;
    while (off < e->count) {
        uint32_t commands = e->words[off++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const unsigned op = commands & 255u;
            if (op >= 0x23 && op <= 0x28) {
                plan_coord(op, e->words + off, coord);
                memcpy(e->coords[vertices], coord, sizeof(coord));
                e->events[events++] = DL_EV_BLOCK | vertices++;
            } else if (op != 0) {
                e->events[events++] = (uint32_t)off | ((uint32_t)op << 20);
            }
            off += s_param_count[op];
        }
    }
    e->nevents = events;
    e->ncoords = vertices;
    e->vertex_plan = true;
    return true;
}

static void vertex_plan(dl_entry *e, const uint32_t *words, size_t count) {
    bool changed = !kj_g3_dl_content_same(e, words, (uint32_t)count);
    if (changed) {
        memcpy(e->words, words, count * 4u);
        dl_drop_recording(e);
        dl_set_reads(e, words, count);
        e->nlayout = 0;
    }
    bool inherited_coord = (e->reads[0] & DL_READS_COORD) != 0;
    bool hit =
        e->vertex_plan && (!inherited_coord || memcmp(e->coord_key, s_coord, sizeof(s_coord)) == 0);
    if (!hit && !compile_vertex_plan(e)) {
        decode_words(words, count);
        return;
    }
    e->last_frame = s_stats.swaps;
#ifndef HGSS_PROFILE_OFF
    ++s_work.plan_calls;
    s_work.plan_hits += hit;
    s_dl_hits += hit;
    s_dl_misses += !hit;
    s_dl_cov[hit ? DLC_HIT : DLC_NEW] += (uint32_t)count;
    const u64 start = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
#ifdef KJ_DL_VERIFY
    size_t off = 0;
    uint32_t event = 0, vertex = 0;
    int16_t coord[3];
    memcpy(coord, s_coord, sizeof(coord));
    while (off < count) {
        uint32_t commands = words[off++];
        for (unsigned k = 0; k < 4; ++k, commands >>= 8) {
            const unsigned op = commands & 255u;
            if (op >= 0x23 && op <= 0x28) {
                plan_coord(op, words + off, coord);
                if (event >= e->nevents || vertex >= e->ncoords ||
                    e->events[event++] != (DL_EV_BLOCK | vertex) ||
                    memcmp(e->coords[vertex++], coord, sizeof(coord)) != 0) {
                    NitroPort_Log("[dlverify] MISMATCH expanded vertex plan %p",
                                  (const void *)words);
                }
            } else if (op != 0 && (event >= e->nevents ||
                                   e->events[event++] != ((uint32_t)off | ((uint32_t)op << 20)))) {
                NitroPort_Log("[dlverify] MISMATCH expanded state plan %p", (const void *)words);
            }
            off += s_param_count[op];
        }
    }
#endif
    for (uint32_t k = 0; k < e->nevents; ++k) {
        uint32_t event = e->events[k];
        if (event & DL_EV_BLOCK) {
#ifndef HGSS_PROFILE_OFF
            ++s_work.emitted_verts;
#endif
            memcpy(s_coord, e->coords[event & ~DL_EV_BLOCK], sizeof(s_coord));
            if (!fast_vertex()) {
                submit_vertex();
            }
        } else {
            hot_command(event >> 20, words + (event & 0xFFFFFu));
        }
    }
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        s_coarse_replay += svcGetSystemTick() - start;
    }
#endif
}

#endif
