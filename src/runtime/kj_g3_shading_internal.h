/*
 * kj_g3_shading_internal.h: vertex, material and light state, DS vertex lighting and
 * texture-coordinate generation.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_SHADING_INTERNAL_H
#define KJ_G3_SHADING_INTERNAL_H

#include "kj_g3_stacks_internal.h"

/* ------------------------------------------------------- vertex state */

static uint16_t s_color = 0x7FFF;
static int16_t s_coord[3];
static int32_t s_texcoord_raw[2]; /* last TEXCOORD, 12.4 */
static int32_t s_texcoord[2];     /* effective, 12.4 */

/* material and lights */
static uint16_t s_diffuse, s_ambient, s_specular, s_emission;
static bool s_use_shininess;
static uint32_t s_shininess[32];
static uint16_t s_light_color[4];
static int32_t s_light_dir[4][3];
static int32_t s_light_half[4][3];
static uint8_t s_product[32][32];
static bool s_products_made;

/* polygon state */
static uint32_t s_attr_pending, s_attr;
static uint32_t s_tex_param, s_tex_pltt;
static uint32_t s_viewport = 0xBFFF0000u; /* 0,0,255,191 */
static int s_primitive;
static bool s_in_begin;

static void make_products(void) {
    for (unsigned a = 0; a < 32; ++a) {
        for (unsigned b = 0; b < 32; ++b) {
            s_product[a][b] = (uint8_t)((a * b + 15) / 31);
        }
    }
    s_products_made = true;
}

/* Lighting results by raw normal: map geometry repeats a handful of
 * normals. Generation-keyed: anything shade() depends on (vector matrix,
 * lights, material, the polygon's light enables) bumps the generation
 * (the same sites as Platinum's port_gx3d.c normal cache). */
#define NORMAL_CACHE 64u
static uint32_t s_normal_gen = 1;
static uint32_t s_lighting_gen = 1;
static bool s_color_gpu, s_color_pending;
static uint32_t s_latched_light_gen;
static kj_lighting s_latched_light;
static int32_t s_latched_normal[3];
static uint32_t s_normal_low, s_normal_high;
/* Texgen source of the last TEXCOORD/NORMAL trigger: xyz, the raw
 * texcoord in effect at trigger time, and the mode. */
static int32_t s_texgen_pending[6];
static uint32_t s_checked_lighting_gen;
static bool s_gpu_context_ok;
static struct {
    uint32_t gen, value;
    uint16_t rgb;
} s_normal_cache[NORMAL_CACHE];

static void normals_changed(void) {
    ++s_normal_gen;
    ++s_lighting_gen;
}

/* Lighting reads only the vector matrix's 3x3 part. NNS restores a matrix
 * per node, and map props are translated, not rotated: comparing content
 * keeps the normal cache warm across objects (O3DS: NORMAL cost 2.2 ms per
 * game frame with the cache flushed at every restore, o3ds-log-0). */
static int32_t s_shade_vec[3][3];

static void vec_changed(void) {
    bool same = true;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            if (s_shade_vec[i][j] != s_vec.m[i][j]) {
                s_shade_vec[i][j] = s_vec.m[i][j];
                same = false;
            }
        }
    }
    if (!same) {
        ++s_normal_gen;
    }
}

static uint16_t shade_uncached(uint32_t value);

/* Material x light-colour products change per material, not per normal.
 * Keep the exact DS 5-bit product table and rounding; animation changes
 * the vector matrix without invalidating these colour-only terms. */
static uint32_t s_light_terms_dirty = 0xFu;
static struct {
    uint8_t ambient[3], diffuse[3], specular[3];
} s_light_terms[4];

static void update_light_terms(unsigned i) {
    for (unsigned c = 0; c < 3; ++c) {
        const unsigned l = (s_light_color[i] >> (5 * c)) & 31u;
        s_light_terms[i].ambient[c] = s_product[(s_ambient >> (5 * c)) & 31u][l];
        s_light_terms[i].diffuse[c] = s_product[(s_diffuse >> (5 * c)) & 31u][l];
        s_light_terms[i].specular[c] = s_product[(s_specular >> (5 * c)) & 31u][l];
    }
    s_light_terms_dirty &= ~(1u << i);
}

static uint16_t shade(uint32_t value) {
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        ++s_sample_normals;
    }
#endif
    const unsigned slot = (unsigned)((value * 2654435761u) >> 26) & (NORMAL_CACHE - 1u);
    if (s_normal_cache[slot].gen == s_normal_gen && s_normal_cache[slot].value == value) {
        return s_normal_cache[slot].rgb;
    }
    const uint16_t rgb = shade_uncached(value);
#ifndef HGSS_PROFILE_OFF
    if (s_coarse_sample) {
        ++s_sample_shade_misses;
    }
#endif
    s_normal_cache[slot].gen = s_normal_gen;
    s_normal_cache[slot].value = value;
    s_normal_cache[slot].rgb = rgb;
    return rgb;
}

static uint16_t shade_uncached(uint32_t value) {
    int32_t normal[3], n[3];
    unsigned r = s_emission & 31u, g = (s_emission >> 5) & 31u, b = (s_emission >> 10) & 31u;

    for (int j = 0; j < 3; ++j) {
        normal[j] = sign_bits(value >> (j * 10), 10) * 8;
    }
    transform_vector(normal, &s_vec, n);
    for (int i = 0; i < 4; ++i) {
        if (!(s_attr & (1u << i))) {
            continue;
        }
        if (s_light_terms_dirty & (1u << i)) {
            update_light_terms((unsigned)i);
        }
        int64_t dot = 0, half_dot = 0;
        for (int j = 0; j < 3; ++j) {
            dot += (int64_t)n[j] * s_light_dir[i][j];
            half_dot += (int64_t)n[j] * s_light_half[i][j];
        }
        int d = (int)(-dot >> 12);
        const unsigned diffuse = d < 0 ? 0u : d > 4096 ? 4096u : (unsigned)d;
        int h = (int)(-half_dot >> 12);
        unsigned spec = h < 0 ? 0u : h > 4096 ? 4096u : (unsigned)h;
        spec = (spec * spec) >> 12;
        if (s_use_shininess) {
            unsigned index = (spec * 128u) >> 12;
            if (index > 127u) {
                index = 127u;
            }
            const unsigned entry = (s_shininess[index >> 2] >> ((index & 3u) * 8u)) & 255u;
            spec = entry * 4096u / 255u;
        }
        for (int c = 0; c < 3; ++c) {
            const unsigned amb = s_light_terms[i].ambient[c];
            const unsigned dif = s_light_terms[i].diffuse[c];
            const unsigned spc = s_light_terms[i].specular[c];
            const unsigned add =
                amb + ((dif * diffuse + 2048u) >> 12) + ((spc * spec + 2048u) >> 12);
            if (c == 0) {
                r += add;
            } else if (c == 1) {
                g += add;
            } else {
                b += add;
            }
        }
    }
    return (uint16_t)((r > 31u ? 31u : r) | ((g > 31u ? 31u : g) << 5) |
                      ((b > 31u ? 31u : b) << 10));
}

static int32_t saturate16(int64_t v) {
    return v < -32768 ? -32768 : v > 32767 ? 32767 : (int32_t)v;
}

/* Texture-coordinate generation (TEXIMAGE_PARAM bits 30-31). Mode 1 at
 * TEXCOORD, mode 2 at NORMAL, mode 3 at each vertex (GBATEK). */
static void texgen(const int32_t *source, int mode) {
    for (int j = 0; j < 2; ++j) {
        int64_t v;
        if (mode == 1) {
            v = (int64_t)source[0] * s_tex.m[0][j] + (int64_t)source[1] * s_tex.m[1][j] +
                (int64_t)s_tex.m[2][j] + s_tex.m[3][j];
            s_texcoord[j] = saturate16(v >> 12);
        } else {
            v = (int64_t)source[0] * s_tex.m[0][j] + (int64_t)source[1] * s_tex.m[1][j] +
                (int64_t)source[2] * s_tex.m[2][j];
            s_texcoord[j] = saturate16((v >> 20) + s_texcoord_raw[j]);
        }
    }
}

#endif
