/*
 * kj_g3_state_list_internal.h: state-only list snapshots and replay.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_STATE_LIST_INTERNAL_H
#define KJ_G3_STATE_LIST_INTERNAL_H

#include "kj_g3_replay_internal.h"

/*
 * Pure state lists. NNS_G3dGlbFlushP sends the same 63 words before every
 * model (Goldenrod: ~105 times per picture): projection and camera loads,
 * four light vectors (transformed by the camera it has just loaded),
 * material, polygon attribute, viewport, light colours, base rotation and
 * scale, texture parameters. Every command is an absolute setter or reads
 * only state the list itself wrote first, so the DS state after it is a
 * function of its words alone. Executed once, the written state groups are
 * kept; an identical list restores them with the invalidations their
 * commands would have made (clip/vector matrix changes, lighting and
 * material generations). O3DS 2524e88: the replay cost ~5k ticks a call.
 */

/* The state groups a list writes, or 0 if any command reads DS state the
 * list has not written first (or is not a setter at all). Stops at the first
 * vertex-data command: for a mixed list the leading state run ends there and
 * *end receives the offset of that command's parameters (the block start).
 * For a state-only list no vertex command exists and *end stays 0. */
static uint32_t dl_pure_mask(const uint32_t *w, size_t n, uint32_t *commands, size_t *end) {
    static const uint32_t target[4] = {PS_PROJ, PS_POS, PS_POS | PS_VEC, PS_TEX};
    uint32_t mask = 0, cmds = 0;
    int mode = -1;
    size_t i = 0;
    *end = 0;
    while (i < n) {
        uint32_t ops = w[i++];
        for (unsigned k = 0; k < 4; ++k, ops >>= 8) {
            const unsigned op = ops & 0xFFu;
            const size_t params = s_param_count[op];
            if (op >= 0x20 && op <= 0x28) {
                *end = i;
                return mask;
            }
            if (params > n - i) {
                return 0;
            }
            const uint32_t v = params != 0 ? w[i] : 0;
            cmds += op != 0;
            switch (op) {
            case 0x00:
                break;
            case 0x10:
                mode = (int)(v & 3u);
                mask |= PS_MODE;
                break;
            case 0x15:
            case 0x16:
            case 0x17:
                if (mode < 0) {
                    return 0;
                }
                mask |= target[mode];
                break;
            case 0x18:
            case 0x19:
            case 0x1A:
            case 0x1C:
                if (mode < 0 || (mask & target[mode]) != target[mode]) {
                    return 0;
                }
                break;
            case 0x1B: /* scale: the position matrix only in mode 2 */
                if (mode < 0 || (mask & target[mode == 2 ? 1 : mode]) == 0) {
                    return 0;
                }
                break;
            case 0x32:
                if (!(mask & PS_VEC)) {
                    return 0;
                }
                mask |= PS_LDIR << (v >> 30);
                break;
            case 0x33:
                mask |= PS_LCOL << (v >> 30);
                break;
            case 0x30:
                mask |= PS_DIFAMB | ((v & 0x8000u) ? PS_COLOR : 0u);
                break;
            case 0x20:
                mask |= PS_COLOR;
                break;
            case 0x31:
                mask |= PS_SPEEMI;
                break;
            case 0x34:
                mask |= PS_SHIN;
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
            case 0x40:
            case 0x41:
                mask |= PS_BEGIN;
                break;
            case 0x60:
                mask |= PS_VP;
                break;
            default:
                return 0;
            }
            i += params;
        }
    }
    *commands = cmds;
    return mask;
}

static void dl_state_capture(dl_state *st, uint32_t mask, uint32_t commands) {
    st->mask = mask;
    st->commands = commands;
    st->mode = s_mtx_mode;
    st->proj = s_proj;
    st->pos = s_pos;
    st->vec = s_vec;
    st->tex = s_tex;
    memcpy(st->light_dir, s_light_dir, sizeof(st->light_dir));
    memcpy(st->light_half, s_light_half, sizeof(st->light_half));
    memcpy(st->light_color, s_light_color, sizeof(st->light_color));
    st->diffuse = s_diffuse;
    st->ambient = s_ambient;
    st->specular = s_specular;
    st->emission = s_emission;
    st->use_shininess = s_use_shininess;
    if (mask & PS_SHIN) {
        memcpy(st->shininess, s_shininess, sizeof(st->shininess));
    }
    st->color = s_color;
    st->attr_pending = s_attr_pending;
    st->tex_param = s_tex_param;
    st->tex_pltt = s_tex_pltt;
    st->viewport = s_viewport;
    if (mask & PS_BEGIN) {
        st->attr = s_attr;
        st->primitive = s_primitive;
        st->prim_count = s_prim_count;
        st->strip_parity = s_strip_parity;
        st->in_begin = s_in_begin;
    }
}

/* The same end state and the same invalidations as executing the list. */
static void dl_state_apply(const dl_state *st) {
    const uint32_t m = st->mask;
#ifndef HGSS_PROFILE_OFF
    s_stats.commands += st->commands;
#endif
    if (m & PS_MODE) {
        s_mtx_mode = st->mode;
    }
    if (m & PS_PROJ) {
#ifndef HGSS_PROFILE_OFF
        ++s_work.epoch_bump_state_apply;
        ++s_work.epoch_bump_total;
#endif
        s_proj = st->proj;
        matrix_ids_changed();
    }
    if (m & PS_POS) {
        s_pos = st->pos;
    }
    if (m & (PS_PROJ | PS_POS)) {
#ifndef HGSS_PROFILE_OFF
        note_clip_dirty(CLIP_REASON_SNAPSHOT);
#endif
        clip_changed();
    }
    if (m & PS_VEC) {
        s_vec = st->vec;
        vec_changed();
    }
    if (m & PS_TEX) {
        s_tex = st->tex;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if ((m & (PS_LDIR << i)) &&
            memcmp(s_light_dir[i], st->light_dir[i], sizeof(s_light_dir[i])) != 0) {
            memcpy(s_light_dir[i], st->light_dir[i], sizeof(s_light_dir[i]));
            memcpy(s_light_half[i], st->light_half[i], sizeof(s_light_half[i]));
            normals_changed();
        }
        if ((m & (PS_LCOL << i)) && s_light_color[i] != st->light_color[i]) {
            s_light_color[i] = st->light_color[i];
            s_light_terms_dirty |= 1u << i;
            normals_changed();
        }
    }
    if ((m & PS_DIFAMB) && (s_diffuse != st->diffuse || s_ambient != st->ambient)) {
        s_diffuse = st->diffuse;
        s_ambient = st->ambient;
        s_light_terms_dirty = 0xFu;
        normals_changed();
    }
    if ((m & PS_SPEEMI) && (s_specular != st->specular || s_emission != st->emission ||
                            s_use_shininess != st->use_shininess)) {
        if (s_specular != st->specular) {
            s_light_terms_dirty = 0xFu;
        }
        s_specular = st->specular;
        s_emission = st->emission;
        s_use_shininess = st->use_shininess;
        normals_changed();
    }
    if ((m & PS_SHIN) && memcmp(s_shininess, st->shininess, sizeof(s_shininess)) != 0) {
        memcpy(s_shininess, st->shininess, sizeof(s_shininess));
        normals_changed();
    }
    if (m & PS_COLOR) {
        s_color_gpu = s_color_pending = false;
        s_color = st->color;
        update_color_rgba();
    }
    if (m & PS_ATTR) {
        s_attr_pending = st->attr_pending;
    }
    if ((m & PS_TEXP) && s_tex_param != st->tex_param) {
        s_tex_param = st->tex_param;
        material_changed();
    }
    if ((m & PS_PLTT) && s_tex_pltt != st->tex_pltt) {
        s_tex_pltt = st->tex_pltt;
        material_changed();
    }
    if ((m & PS_VP) && s_viewport != st->viewport) {
        s_viewport = st->viewport;
        material_changed();
    }
    if (m & PS_BEGIN) {
        /* BEGIN's pending-attribute transition, with the same invalidations;
         * the assembly state is restored as BEGIN/END left it. */
        if (s_attr != st->attr) {
            if ((s_attr ^ st->attr) & 0xFu) {
                normals_changed();
            }
            s_attr = st->attr;
            material_changed();
            update_color_rgba();
        }
        s_primitive = st->primitive;
        s_prim_count = st->prim_count;
        s_strip_parity = st->strip_parity;
        s_in_begin = st->in_begin;
    }
}

/* The last packed command word of a list: NNS rewrites the GLB's base
 * rotation, translation, scale and texture parameters (its last word's
 * commands) for every model, while the camera, lights and material before
 * it stay fixed for a picture. The snapshot covers the words before it. */
static size_t dl_last_command_word(const uint32_t *w, size_t n) {
    size_t i = 0, last = 0;
    while (i < n) {
        uint32_t ops = w[i];
        last = i++;
        for (unsigned k = 0; k < 4; ++k, ops >>= 8) {
            i += s_param_count[ops & 0xFFu];
        }
    }
    return last;
}

#ifdef KJ_DL_VERIFY
static void dl_state_verify(const dl_state *st, const uint32_t *words) {
    dl_state live;
    dl_state_capture(&live, st->mask, st->commands);
    const uint32_t m = st->mask;
    bool same =
        (!(m & PS_MODE) || live.mode == st->mode) &&
        (!(m & PS_PROJ) || memcmp(&live.proj, &st->proj, sizeof(kj_g3_mtx)) == 0) &&
        (!(m & PS_POS) || memcmp(&live.pos, &st->pos, sizeof(kj_g3_mtx)) == 0) &&
        (!(m & PS_VEC) || memcmp(&live.vec, &st->vec, sizeof(kj_g3_mtx)) == 0) &&
        (!(m & PS_TEX) || memcmp(&live.tex, &st->tex, sizeof(kj_g3_mtx)) == 0) &&
        (!(m & PS_DIFAMB) || (live.diffuse == st->diffuse && live.ambient == st->ambient)) &&
        (!(m & PS_SPEEMI) || (live.specular == st->specular && live.emission == st->emission &&
                              live.use_shininess == st->use_shininess)) &&
        (!(m & PS_SHIN) || memcmp(live.shininess, st->shininess, sizeof(st->shininess)) == 0) &&
        (!(m & PS_COLOR) || live.color == st->color) &&
        (!(m & PS_ATTR) || live.attr_pending == st->attr_pending) &&
        (!(m & PS_TEXP) || live.tex_param == st->tex_param) &&
        (!(m & PS_PLTT) || live.tex_pltt == st->tex_pltt) &&
        (!(m & PS_VP) || live.viewport == st->viewport) &&
        (!(m & PS_BEGIN) ||
         (live.attr == st->attr && live.primitive == st->primitive &&
          live.prim_count == st->prim_count && live.strip_parity == st->strip_parity &&
          live.in_begin == st->in_begin));
    for (unsigned i = 0; i < 4; ++i) {
        same = same &&
               (!(m & (PS_LDIR << i)) ||
                (memcmp(live.light_dir[i], st->light_dir[i], sizeof(st->light_dir[i])) == 0 &&
                 memcmp(live.light_half[i], st->light_half[i], sizeof(st->light_half[i])) == 0));
        same = same && (!(m & (PS_LCOL << i)) || live.light_color[i] == st->light_color[i]);
    }
    if (!same) {
        NitroPort_Log("[dlverify] MISMATCH pure state list %p", (const void *)words);
    }
}
#endif

/* State-only list hit. With an identical pure prefix, restore its end state
 * and execute only the commands of the last packed word; otherwise execute
 * every command and keep the prefix's result for the next call. */
static void dl_state_replay(dl_entry *e, const uint32_t *words, size_t count) {
#ifndef HGSS_PROFILE_OFF
    const u64 t = s_coarse_sample ? svcGetSystemTick() : 0;
#endif
    dl_state *st = e->snap;
    const bool has_prefix = st != NULL && st->mask != 0;
#ifdef KJ_G3_REPLAY_DIAG
    /* Snapshot-hit word compare: the rest of the unexplained remainder
     * (unowa-pndse LOG220). Timed on every sampled call, outside the
     * rotating stages, exactly like copy. */
    const bool compare_timed = s_coarse_sample && has_prefix;
    const u64 compare_start = compare_timed ? svcGetSystemTick() : 0;
#endif
    const bool hit = has_prefix && kj_bytes_same(e->words, words, st->split * 4u);
#ifdef KJ_G3_REPLAY_DIAG
    if (compare_timed) {
        s_replay_compare_ticks += svcGetSystemTick() - compare_start;
    }
#endif
    uint32_t k = 0;
    if (hit) {
#ifdef KJ_DL_VERIFY
        for (; k < e->nevents && (e->events[k] & 0xFFFFFu) <= st->split; ++k) {
            replay_exec(e->events[k] >> 20, words + (e->events[k] & 0xFFFFFu));
        }
        dl_state_verify(st, words);
#else
        replay_apply(st);
        k = st->first_tail;
#endif
    } else {
        const size_t split = dl_last_command_word(words, count);
        uint32_t commands = 0;
        size_t end = 0;
        const uint32_t mask = split != 0 ? dl_pure_mask(words, split, &commands, &end) : 0;
        if (mask != 0 && st == NULL) {
            st = e->snap = dl_alloc(sizeof(dl_state));
        }
#ifdef KJ_G3_REPLAY_DIAG
        /* Per-event dispatch loop. The rotating state stage times execute()
         * on the calls it selects, so time the whole loop only on the other
         * sampled calls; the buckets stay disjoint. */
        const bool miss_dispatch_timed =
            s_coarse_sample && s_replay_stage_sel != REPLAY_STAGE_STATE;
        const u64 miss_dispatch_start = miss_dispatch_timed ? svcGetSystemTick() : 0;
#endif
        for (; k < e->nevents && (e->events[k] & 0xFFFFFu) <= split; ++k) {
            replay_exec(e->events[k] >> 20, words + (e->events[k] & 0xFFFFFu));
        }
#ifdef KJ_G3_REPLAY_DIAG
        if (miss_dispatch_timed) {
            s_replay_dispatch_ticks += svcGetSystemTick() - miss_dispatch_start;
        }
#endif
        if (st != NULL) {
            st->mask = 0;
            if (mask != 0) {
#ifdef KJ_G3_REPLAY_DIAG
                const bool capture_timed = s_coarse_sample;
                const u64 capture_start = capture_timed ? svcGetSystemTick() : 0;
#endif
                memcpy(e->words, words, split * 4u);
                dl_state_capture(st, mask, commands);
#ifdef KJ_G3_REPLAY_DIAG
                if (capture_timed) {
                    s_replay_capture_ticks += svcGetSystemTick() - capture_start;
                }
#endif
                st->split = (uint32_t)split;
                st->first_tail = k;
            }
        }
    }
#ifdef KJ_G3_REPLAY_DIAG
    const bool tail_dispatch_timed = s_coarse_sample && s_replay_stage_sel != REPLAY_STAGE_STATE;
    const u64 tail_dispatch_start = tail_dispatch_timed ? svcGetSystemTick() : 0;
#endif
    for (; k < e->nevents; ++k) {
        replay_exec(e->events[k] >> 20, words + (e->events[k] & 0xFFFFFu));
    }
#ifdef KJ_G3_REPLAY_DIAG
    if (tail_dispatch_timed) {
        s_replay_dispatch_ticks += svcGetSystemTick() - tail_dispatch_start;
    }
#endif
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
