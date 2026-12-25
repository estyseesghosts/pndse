/*
 * kj_g3_key_internal.h: display-list entry keys and entry storage.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_KEY_INTERNAL_H
#define KJ_G3_KEY_INTERNAL_H

#include "kj_g3_record_internal.h"

/* The unused tail is not part of the key. Most map lists consume neither
 * texgen matrices nor shininess; clearing/comparing those bytes on every
 * cache lookup needlessly streams through the ARM11's small data cache.
 * All bytes in the selected prefix are initialized, including padding. */
static size_t dl_key_size(bool lit, bool texgen, uint32_t reads) {
    if (lit) {
        return s_use_shininess ? sizeof(dl_key) : offsetof(dl_key, shininess);
    }
    return texgen || (reads & DL_READS_TEXM) ? offsetof(dl_key, vec) : offsetof(dl_key, texm);
}

#ifndef HGSS_PROFILE_OFF
/* Field name for the first differing key word (#29 attribution). */
static const char *dl_key_field(unsigned word) {
    static const char *const head[] = {"attr_pending", "attr",     "tex_param",
                                       "tex_pltt",     "viewport", "color"};
    if (word < sizeof(head) / sizeof(head[0])) {
        return head[word];
    }
    if (word == 6) {
        return "coord01";
    }
    if (word == 7) {
        return "coord2";
    }
    if (word < 10) {
        return "texcoord";
    }
    if (word < 12) {
        return "texcoord_raw";
    }
    if (word == 12) {
        return "mtx_mode";
    }
    if (word < 29) {
        return "texm";
    }
    if (word < 38) {
        return "vec";
    }
    if (word < 50) {
        return "light_dir";
    }
    if (word < 62) {
        return "light_half";
    }
    if (word < 66) {
        return "light_color";
    }
    if (word < 70) {
        return "material";
    }
    if (word == 70) {
        return "use_shininess";
    }
    return "shininess";
}
#endif

static void dl_make_key(dl_key *k, bool lit, bool texgen, uint32_t reads) {
    if (reads & DL_READS_COLOR) {
        resolve_color();
    }
    memset(k, 0, dl_key_size(lit, texgen, reads));
    k->attr_pending = s_attr_pending;
    k->attr = s_attr;
    k->tex_param = s_tex_param;
    k->tex_pltt = s_tex_pltt;
    k->viewport = s_viewport;
    if (reads & DL_READS_COLOR) {
        k->color = s_color;
    }
    if (reads & DL_READS_COORD) {
        k->coord01 = (uint16_t)s_coord[0] | ((uint32_t)(uint16_t)s_coord[1] << 16);
        k->coord2 = (uint16_t)s_coord[2];
    }
    if (reads & DL_READS_TEXCOORD) {
        k->texcoord[0] = s_texcoord[0];
        k->texcoord[1] = s_texcoord[1];
        k->texcoord_raw[0] = s_texcoord_raw[0];
        k->texcoord_raw[1] = s_texcoord_raw[1];
    }
    k->mtx_mode = (uint32_t)s_mtx_mode;
    if (texgen || (reads & DL_READS_TEXM)) {
        memcpy(k->texm, s_tex.m, sizeof(k->texm));
    }
    if (lit) {
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                k->vec[i][j] = s_vec.m[i][j];
            }
        }
        memcpy(k->light_dir, s_light_dir, sizeof(k->light_dir));
        memcpy(k->light_half, s_light_half, sizeof(k->light_half));
        for (int i = 0; i < 4; ++i) {
            k->light_color[i] = s_light_color[i];
        }
        k->material[0] = s_diffuse;
        k->material[1] = s_ambient;
        k->material[2] = s_specular;
        k->material[3] = s_emission;
        k->use_shininess = s_use_shininess;
        if (s_use_shininess) {
            memcpy(k->shininess, s_shininess, sizeof(k->shininess));
        }
    }
}

/* Compare live inputs in place, classifying the difference found. A hit
 * must not clear and fill a temporary key before comparing it: most lists
 * replay every frame. Keep the stored key as an exact snapshot, with no
 * hash/generation collision assumption. Coffeepot
 * cpu-optimization.md: small hot data, avoid repeated copies.
 *
 * Returns 0 when every compared field matches, DL_KEY_DIFF_TEXM when the
 * texture matrix is the only difference, and DL_KEY_DIFF_OTHER for any
 * other difference (checked first, so it short-circuits). Field compares
 * are inline word loops instead of memcmp calls: the fixed sizes let the
 * compiler unroll them, and a texgen-baked entry needs only this one pass
 * where a full+except pair compared everything twice. */
#define DL_KEY_DIFF_TEXM 1u
#define DL_KEY_DIFF_OTHER 2u

static uint32_t dl_key_diff(const dl_key *k, bool lit, bool texgen, uint32_t reads,
                            bool skip_texm) {
    if (reads & DL_READS_COLOR) {
        resolve_color();
    }
    if (k->attr_pending != s_attr_pending || k->attr != s_attr || k->tex_param != s_tex_param ||
        k->tex_pltt != s_tex_pltt || k->viewport != s_viewport ||
        k->mtx_mode != (uint32_t)s_mtx_mode) {
        return DL_KEY_DIFF_OTHER;
    }
    if ((reads & DL_READS_COLOR) && k->color != s_color) {
        return DL_KEY_DIFF_OTHER;
    }
    if ((reads & DL_READS_COORD) &&
        (k->coord01 != ((uint16_t)s_coord[0] | ((uint32_t)(uint16_t)s_coord[1] << 16)) ||
         k->coord2 != (uint16_t)s_coord[2])) {
        return DL_KEY_DIFF_OTHER;
    }
    if ((reads & DL_READS_TEXCOORD) &&
        (k->texcoord[0] != s_texcoord[0] || k->texcoord[1] != s_texcoord[1] ||
         k->texcoord_raw[0] != s_texcoord_raw[0] || k->texcoord_raw[1] != s_texcoord_raw[1])) {
        return DL_KEY_DIFF_OTHER;
    }
    if (lit) {
        for (unsigned i = 0; i < 3; ++i) {
            for (unsigned j = 0; j < 3; ++j) {
                if (k->vec[i][j] != s_vec.m[i][j]) {
                    return DL_KEY_DIFF_OTHER;
                }
            }
        }
        for (unsigned i = 0; i < 4; ++i) {
            for (unsigned j = 0; j < 3; ++j) {
                if (k->light_dir[i][j] != s_light_dir[i][j] ||
                    k->light_half[i][j] != s_light_half[i][j]) {
                    return DL_KEY_DIFF_OTHER;
                }
            }
            if (k->light_color[i] != s_light_color[i]) {
                return DL_KEY_DIFF_OTHER;
            }
        }
        if (k->material[0] != s_diffuse || k->material[1] != s_ambient ||
            k->material[2] != s_specular || k->material[3] != s_emission ||
            k->use_shininess != s_use_shininess) {
            return DL_KEY_DIFF_OTHER;
        }
        if (s_use_shininess) {
            for (unsigned i = 0; i < 32; ++i) {
                if (k->shininess[i] != s_shininess[i]) {
                    return DL_KEY_DIFF_OTHER;
                }
            }
        }
    }
    if (!skip_texm && (texgen || (reads & DL_READS_TEXM))) {
        for (unsigned i = 0; i < 4; ++i) {
            for (unsigned j = 0; j < 4; ++j) {
                if (k->texm[i][j] != s_tex.m[i][j]) {
                    return DL_KEY_DIFF_TEXM;
                }
            }
        }
    }
    return 0;
}

static bool dl_key_matches(const dl_key *k, bool lit, bool texgen, uint32_t reads) {
    return dl_key_diff(k, lit, texgen, reads, false) == 0;
}

/* One-pass hit test for the FIFO path: a full match, or a texgen-baked
 * entry whose only difference is the texture matrix (replay regenerates
 * texcoords from the current matrix). The classification comes from this
 * same compare and is handed to replay as its regen flag: a full hit
 * keeps the baked texcoords (static-texm frames are most of free roam,
 * and regenerating them per vertex per replay was pure loss), while a
 * texm-only hit regenerates. Deciding at replay time instead could
 * disagree with this compare. *regen is set only on a texm-only hit. */
static bool dl_key_hit_regen(const dl_key *k, bool lit, bool texgen, uint32_t reads,
                             bool texgen_baked, bool *regen) {
    const uint32_t diff = dl_key_diff(k, lit, texgen, reads, false);
    if (diff == DL_KEY_DIFF_OTHER) {
        *regen = false;
        return false;
    }
    if (diff == DL_KEY_DIFF_TEXM && !texgen_baked) {
        *regen = false;
        return false;
    }
    *regen = diff == DL_KEY_DIFF_TEXM;
    return true;
}

static bool dl_key_hit(const dl_key *k, bool lit, bool texgen, uint32_t reads, bool texgen_baked) {
    bool regen = false;
    return dl_key_hit_regen(k, lit, texgen, reads, texgen_baked, &regen);
}

/* dl_key_matches with the texture-matrix compare removed. A texgen-baked
 * entry replays its baked vertices and regenerates texcoords from the
 * current matrix, so a matrix-only difference is not a miss; every other
 * field the baked vertices depend on must still match exactly. */
static bool dl_key_matches_except_texm(const dl_key *k, bool lit, uint32_t reads) {
    return dl_key_diff(k, lit, false, reads, true) == 0;
}

/* One lookup per eligible list on the FIFO path. The eight-probe replacement
 * policy and the entry array belong to the store; the caller keeps the
 * pointer-identity plus word-count validation next to the live decode state. */
static dl_entry *dl_slot(const uint32_t *ptr, uint32_t count) {
    return kj_g3_dl_store_lookup(ptr, count);
}

/* The recording's storage stays with the entry (capacities in cap_*): a list
 * re-recorded every frame or two (keyed on changing entry state) reuses it
 * instead of filling the arena, whose flush re-records everything in one
 * frame (Goldenrod: 29.6 ms logic against 13.7, twice per 600 frames). */
static void dl_drop_recording(dl_entry *e) {
    if (e->snap != NULL) {
        e->snap->mask = 0;
    }
    if (e->cull_snap != NULL) {
        e->cull_snap->mask = 0;
    }
    e->nevents = e->nblocks = e->nimports = e->nverts = e->nidx = 0;
    e->recorded = false;
    e->command_plan = false;
    e->vertex_plan = false;
}

/* Room for need elements in *ptr: the existing storage if large enough. The
 * store owns the bounded arena arithmetic; this wrapper keeps the record path
 * close to the frame state that supplies the capacities. */
static bool dl_reserve(void **ptr, uint32_t *cap, uint32_t need, uint32_t elem) {
    return kj_g3_dl_store_reserve(ptr, cap, need, elem);
}

static void dl_free(dl_entry *e) {
    memset(e, 0, sizeof(*e));
}

static void dl_capture_exit(dl_exit *x, uint32_t v0) {
    resolve_color();
    x->color = s_color;
    memcpy(x->coord, s_coord, sizeof(x->coord));
    x->texcoord[0] = s_texcoord[0];
    x->texcoord[1] = s_texcoord[1];
    x->texcoord_raw[0] = s_texcoord_raw[0];
    x->texcoord_raw[1] = s_texcoord_raw[1];
    x->in_begin = s_in_begin;
    x->primitive = s_primitive;
    x->prim_count = s_prim_count;
    x->strip_parity = s_strip_parity;
    x->prim_valid = true;
    unsigned need = 0;
    if (s_in_begin) {
        switch (s_primitive) {
        case 0:
            need = s_prim_count % 3u;
            break;
        case 1:
            need = s_prim_count % 4u;
            break;
        case 2:
            need = s_prim_count < 2u ? s_prim_count : 2u;
            break;
        default:
            need = s_prim_count < 3u ? s_prim_count : 3u;
            break;
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (i < need) {
            x->prim_rel[i] = s_prim_verts[i] - v0;
            if (s_prim_verts[i] < v0) {
                x->prim_valid = false;
            }
        } else {
            x->prim_rel[i] = 0;
        }
    }
}

static void decode_words_impl(const uint32_t *words, size_t count);

#endif
