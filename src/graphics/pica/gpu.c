/*
 * gpu.c: shader programs, vertex layouts, the 2D quad arena and state
 * helpers.
 *
 * The 2D arena is one linear buffer reset per frame; it is safe to rewrite
 * because kj_ctr_publish_frame starts with C3D_FrameBegin(0), which waits
 * for the previous frame's GPU work. Quads are drawn indexed from a static
 * index buffer (0,1,2, 2,1,3 per quad), so a draw of N quads is one
 * C3D_DrawElements with no per-frame index writes.
 */

#include "graphics/pica/gpu.h"

#include "diagnostics/log.h"
#include "graphics/world_view.h"

#include <3ds.h>
#include <string.h>

/* Shader blobs assembled by the build (picasso + bin2s). */
extern const u8 g2d_shbin[];
extern const u32 g2d_shbin_size;
extern const u8 g2d_cap_shbin[];
extern const u32 g2d_cap_shbin_size;
extern const u8 g3d_shbin[];
extern const u32 g3d_shbin_size;
extern const u8 g3d_lit_shbin[];
extern const u32 g3d_lit_shbin_size;

#define ARENA_QUADS 16384u

static DVLB_s *s_dvlb_2d, *s_dvlb_cap, *s_dvlb_3d, *s_dvlb_lit;
static shaderProgram_s s_prog_2d, s_prog_cap, s_prog_3d, s_prog_lit;
static bool s_prog_2d_ready, s_prog_cap_ready, s_prog_3d_ready, s_prog_lit_ready;
static kj_lit_uniforms s_lit;
static int s_lit_palette, s_lit_texscale;
static C3D_AttrInfo s_attr_2d, s_attr_3d;
static kj_program_id s_program;
static C3D_Tex *s_bound[3];
static uint32_t s_tex_epoch;
static int s_uloc_xform, s_uloc_uvscale, s_uloc_palette, s_uloc_texscale;
static int s_uloc_cap_xform, s_uloc_cap_uvscale;

static kj_v2d *s_arena;
static const kj_v2d *s_bound_base;
static uint16_t *s_quad_indices;
static uint32_t s_arena_used, s_arena_dropped;

bool kj_gpu_init(void) {
    s_dvlb_2d = DVLB_ParseFile((u32 *)g2d_shbin, g2d_shbin_size);
    s_dvlb_cap = DVLB_ParseFile((u32 *)g2d_cap_shbin, g2d_cap_shbin_size);
    s_dvlb_3d = DVLB_ParseFile((u32 *)g3d_shbin, g3d_shbin_size);
    s_dvlb_lit = DVLB_ParseFile((u32 *)g3d_lit_shbin, g3d_lit_shbin_size);
    if (s_dvlb_2d == NULL || s_dvlb_cap == NULL || s_dvlb_3d == NULL || s_dvlb_lit == NULL) {
        kj_log("[gpu] shader parse failed");
        goto fail;
    }
    /* shaderProgramInit returns a Result (0 = success), not bool. */
    s_prog_2d_ready = R_SUCCEEDED(shaderProgramInit(&s_prog_2d));
    if (!s_prog_2d_ready) {
        kj_log("[gpu] 2D shader program init failed");
        goto fail;
    }
    shaderProgramSetVsh(&s_prog_2d, &s_dvlb_2d->DVLE[0]);
    s_prog_cap_ready = R_SUCCEEDED(shaderProgramInit(&s_prog_cap));
    if (!s_prog_cap_ready) {
        kj_log("[gpu] 2D capture shader program init failed");
        goto fail;
    }
    shaderProgramSetVsh(&s_prog_cap, &s_dvlb_cap->DVLE[0]);
    s_prog_3d_ready = R_SUCCEEDED(shaderProgramInit(&s_prog_3d));
    if (!s_prog_3d_ready) {
        kj_log("[gpu] 3D shader program init failed");
        goto fail;
    }
    shaderProgramSetVsh(&s_prog_3d, &s_dvlb_3d->DVLE[0]);
    s_prog_lit_ready = R_SUCCEEDED(shaderProgramInit(&s_prog_lit));
    if (!s_prog_lit_ready) {
        kj_log("[gpu] lit shader program init failed");
        goto fail;
    }
    shaderProgramSetVsh(&s_prog_lit, &s_dvlb_lit->DVLE[0]);
    s_lit_palette = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "palette");
    s_lit_texscale = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "texscale");
    s_lit.direction = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "light_dir_hi");
    s_lit.direction_low = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "light_dir_lo");
    s_lit.half = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "light_half_hi");
    s_lit.half_low = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "light_half_lo");
    s_lit.ambient = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "ambient");
    s_lit.diffuse = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "diffuse");
    s_lit.specular = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "specular");
    s_lit.emission = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "emission");
    s_lit.params = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "params");
    s_lit.shininess = shaderInstanceGetUniformLocation(s_prog_lit.vertexShader, "shininess");
    s_uloc_xform = shaderInstanceGetUniformLocation(s_prog_2d.vertexShader, "xform");
    s_uloc_uvscale = shaderInstanceGetUniformLocation(s_prog_2d.vertexShader, "uvscale");
    s_uloc_cap_xform = shaderInstanceGetUniformLocation(s_prog_cap.vertexShader, "xform");
    s_uloc_cap_uvscale = shaderInstanceGetUniformLocation(s_prog_cap.vertexShader, "uvscale");
    s_uloc_palette = shaderInstanceGetUniformLocation(s_prog_3d.vertexShader, "palette");
    s_uloc_texscale = shaderInstanceGetUniformLocation(s_prog_3d.vertexShader, "texscale");

    AttrInfo_Init(&s_attr_2d);
    AttrInfo_AddLoader(&s_attr_2d, 0, GPU_SHORT, 2);         /* v0 position */
    AttrInfo_AddLoader(&s_attr_2d, 1, GPU_SHORT, 2);         /* v1 texcoord */
    AttrInfo_AddLoader(&s_attr_2d, 2, GPU_UNSIGNED_BYTE, 4); /* v2 colour */

    AttrInfo_Init(&s_attr_3d);
    AttrInfo_AddLoader(&s_attr_3d, 0, GPU_SHORT, 3);         /* v0 position */
    AttrInfo_AddLoader(&s_attr_3d, 1, GPU_UNSIGNED_BYTE, 4); /* v1 colour */
    AttrInfo_AddLoader(&s_attr_3d, 2, GPU_SHORT, 2);         /* v2 texcoord */
    AttrInfo_AddLoader(&s_attr_3d, 3, GPU_UNSIGNED_BYTE, 2); /* v3 matrix index, pad */

    s_arena = linearAlloc(ARENA_QUADS * 4u * sizeof(kj_v2d));
    s_quad_indices = linearAlloc(ARENA_QUADS * 6u * sizeof(uint16_t));
    if (s_arena == NULL || s_quad_indices == NULL) {
        kj_log("[gpu] out of linear memory for the 2D arena");
        goto fail;
    }
    for (uint32_t q = 0; q < ARENA_QUADS; ++q) {
        const uint16_t b = (uint16_t)(q * 4u);
        uint16_t *i = s_quad_indices + q * 6u;
        i[0] = b;
        i[1] = (uint16_t)(b + 1);
        i[2] = (uint16_t)(b + 2);
        i[3] = (uint16_t)(b + 2);
        i[4] = (uint16_t)(b + 1);
        i[5] = (uint16_t)(b + 3);
    }
    return true;

fail:
    kj_gpu_exit();
    return false;
}

void kj_gpu_exit(void) {
    /* Reverse acquisition order. Every stage is tracked separately so a
     * partial init (failed DVLB, program or arena allocation) is safely
     * destroyable and a second call is harmless. */
    if (s_prog_lit_ready) {
        shaderProgramFree(&s_prog_lit);
        s_prog_lit_ready = false;
    }
    if (s_prog_3d_ready) {
        shaderProgramFree(&s_prog_3d);
        s_prog_3d_ready = false;
    }
    if (s_prog_2d_ready) {
        shaderProgramFree(&s_prog_2d);
        s_prog_2d_ready = false;
    }
    if (s_prog_cap_ready) {
        shaderProgramFree(&s_prog_cap);
        s_prog_cap_ready = false;
    }
    if (s_dvlb_lit != NULL) {
        DVLB_Free(s_dvlb_lit);
        s_dvlb_lit = NULL;
    }
    if (s_dvlb_3d != NULL) {
        DVLB_Free(s_dvlb_3d);
        s_dvlb_3d = NULL;
    }
    if (s_dvlb_cap != NULL) {
        DVLB_Free(s_dvlb_cap);
        s_dvlb_cap = NULL;
    }
    if (s_dvlb_2d != NULL) {
        DVLB_Free(s_dvlb_2d);
        s_dvlb_2d = NULL;
    }
    if (s_arena != NULL) {
        linearFree(s_arena);
        s_arena = NULL;
    }
    if (s_quad_indices != NULL) {
        linearFree(s_quad_indices);
        s_quad_indices = NULL;
    }
    s_arena_used = 0;
    s_arena_dropped = 0;
    kj_gpu_invalidate();
}

void kj_gpu_invalidate(void) {
    s_program = KJ_PROGRAM_NONE;
    s_bound_base = NULL;
    s_bound[0] = s_bound[1] = s_bound[2] = NULL;
    ++s_tex_epoch;
}

void kj_gpu_use_program(kj_program_id id) {
    if (s_program == id) {
        return;
    }
    s_program = id;
    if (id == KJ_PROGRAM_2D || id == KJ_PROGRAM_2D_CAP) {
        C3D_BindProgram(id == KJ_PROGRAM_2D_CAP ? &s_prog_cap : &s_prog_2d);
        C3D_SetAttrInfo(&s_attr_2d);
        C3D_BufInfo *bi = C3D_GetBufInfo();
        BufInfo_Init(bi);
        BufInfo_Add(bi, s_arena, sizeof(kj_v2d), 3, 0x210);
        s_bound_base = s_arena;
    } else if (id == KJ_PROGRAM_3D || id == KJ_PROGRAM_3D_LIT) {
        C3D_BindProgram(id == KJ_PROGRAM_3D_LIT ? &s_prog_lit : &s_prog_3d);
        C3D_SetAttrInfo(&s_attr_3d);
        /* the 3D module binds its vertex buffer */
    }
}

void kj_gpu_bind_texture(int unit, C3D_Tex *tex) {
    if (s_bound[unit] == tex) {
        return;
    }
    s_bound[unit] = tex;
    ++s_tex_epoch;
    C3D_TexBind(unit, tex);
}

void kj_gpu_bind_texture_force(int unit, C3D_Tex *tex) {
    s_bound[unit] = tex;
    ++s_tex_epoch;
    C3D_TexBind(unit, tex);
}

uint32_t kj_gpu_tex_epoch(void) {
    return s_tex_epoch;
}

kj_v2d *kj_gpu_quads_alloc(uint32_t quads, uint32_t *first_quad) {
    if (s_arena_used + quads > ARENA_QUADS) {
#ifndef HGSS_PROFILE_OFF
        s_arena_dropped += quads;
#endif
        return NULL;
    }
    *first_quad = s_arena_used;
    kj_v2d *v = s_arena + s_arena_used * 4u;
    s_arena_used += quads;
    return v;
}

void kj_gpu_quads_reset(void) {
    s_arena_used = 0;
}

void kj_gpu_quads_reset_to(uint32_t used) {
    if (used <= s_arena_used) {
        s_arena_used = used;
    }
}

uint32_t kj_gpu_quads_dropped(void) {
    const uint32_t d = s_arena_dropped;
    s_arena_dropped = 0;
    return d;
}

static void bind_base(const kj_v2d *base) {
    if (s_bound_base == base) {
        return;
    }
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, base, sizeof(kj_v2d), 3, 0x210);
    s_bound_base = base;
}

void kj_gpu_draw_quads_from(const kj_v2d *base, uint32_t count) {
    if (count == 0) {
        return;
    }
    bind_base(base);
    C3D_DrawElements(GPU_TRIANGLES, (int)(count * 6u), C3D_UNSIGNED_SHORT, s_quad_indices);
}

void kj_gpu_draw_quads(uint32_t first, uint32_t count) {
    if (count == 0) {
        return;
    }
    bind_base(s_arena);
    C3D_DrawElements(GPU_TRIANGLES, (int)(count * 6u), C3D_UNSIGNED_SHORT,
                     s_quad_indices + first * 6u);
}

int kj_gpu_uloc_2d_xform(void) {
    return s_program == KJ_PROGRAM_2D_CAP ? s_uloc_cap_xform : s_uloc_xform;
}

int kj_gpu_uloc_2d_uvscale(void) {
    return s_program == KJ_PROGRAM_2D_CAP ? s_uloc_cap_uvscale : s_uloc_uvscale;
}

int kj_gpu_uloc_3d_palette(void) {
    return s_program == KJ_PROGRAM_3D_LIT ? s_lit_palette : s_uloc_palette;
}

int kj_gpu_uloc_3d_texscale(void) {
    return s_program == KJ_PROGRAM_3D_LIT ? s_lit_texscale : s_uloc_texscale;
}

const kj_lit_uniforms *kj_gpu_lit_uniforms(void) {
    return &s_lit;
}

void kj_gpu_tev_texture_modulate(void) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    for (int i = 1; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
}

void kj_gpu_tev_vertex_color(void) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    for (int i = 1; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
}

void kj_gpu_tev_constant(uint32_t rgba) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    C3D_TexEnvColor(env, rgba);
    for (int i = 1; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
}

void kj_gpu_scissor_target(int screen_w, int screen_h, int x0, int y0, int x1, int y1) {
    int rect[4], rotated[4];

    /* Clipping happens in signed physical coordinates, before the portrait
     * render-target rotation; negative offsets must never wrap to unsigned. */
    rect[0] = x0 < 0 ? 0 : (x0 > screen_w ? screen_w : x0);
    rect[1] = y0 < 0 ? 0 : (y0 > screen_h ? screen_h : y0);
    rect[2] = x1 < 0 ? 0 : (x1 > screen_w ? screen_w : x1);
    rect[3] = y1 < 0 ? 0 : (y1 > screen_h ? screen_h : y1);
    kj_world_view_rotate_scissor(screen_w, screen_h, rect, rotated);
    if (rotated[0] >= rotated[2] || rotated[1] >= rotated[3]) {
        C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
        return;
    }
    C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)rotated[0], (u32)rotated[1], (u32)rotated[2],
                   (u32)rotated[3]);
}

void kj_gpu_scissor_active(int surface_w, int surface_h, int x0, int y0, int x1, int y1) {
    int rect[4], out[4];
    rect[0] = x0;
    rect[1] = y0;
    rect[2] = x1;
    rect[3] = y1;
    kj_world_view_plain_scissor(surface_w, surface_h, rect, out);
    if (out[0] >= out[2] || out[1] >= out[3]) {
        C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
        return;
    }
    C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)out[0], (u32)out[1], (u32)out[2], (u32)out[3]);
}

void kj_gpu_scissor(int screen_w, int x0, int y0, int x1, int y1) {
    kj_gpu_scissor_target(screen_w, 240, x0, y0, x1, y1);
}

void kj_gpu_scissor_off(void) {
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}
