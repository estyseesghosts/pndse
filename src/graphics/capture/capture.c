/*
 * capture.c: GPU display capture (see capture.h and docs/gen5-display.md).
 *
 * Buffers:
 *   - one 256x256 RGBA5551 texture pair per captured bank A-D (front holds
 *     the latest capture served to consumers; back is rendered into next);
 *   - one 256x256 RGBA5551 scratch for composed/3D source A when the mode
 *     blends it with source B;
 *   - one shared 256x256 depth/stencil buffer used only while rendering
 *     source A (the blend passes draw full-screen quads with depth and
 *     stencil off).
 * All GPU-visible allocations are vramAlloc / C3D_TexInitVRAM and are made
 * lazily, so a game that never arms DISPCAPCNT spends no VRAM here.
 */
#include "graphics/capture/capture.h"

#include "diagnostics/log.h"
#include "runtime/kj_capture_rules.h"
#include "graphics/g2d/bitmap.h"
#include "graphics/g2d/g2d.h"
#include "graphics/pica/gpu.h"
#include "graphics/pica/targets.h"
#include "runtime/kj_vram_watch.h"

#include <3ds.h>
#include <citro3d.h>
#include <string.h>

#define CAP_TEX_W 256
#define CAP_TEX_H 256
#define CAP_DEPTH_BYTES (CAP_TEX_W * CAP_TEX_H * 4u)
#define CAP_BANK_COUNT 4u
#define CAP_LOG_MAX 8u

typedef struct cap_slot {
    bool valid;
    bool allocated;
    uint8_t bank;
    uint32_t reg;
    uint32_t write_ofs;
    int width, height;
    uint32_t lcdc_offset;
    uint32_t bank_size;
    C3D_Tex tex[2];
    uint32_t front;
    uint32_t stamp;
    uint32_t last_used;
} cap_slot;

static cap_slot s_slots[CAP_BANK_COUNT];
static C3D_Tex s_scratch;
static bool s_scratch_ready;
static void *s_depth;
static const kj_frame_input *s_in;
static uint32_t s_use_clock;
static uint32_t s_logged;

/* The reusable render-target wrapper for one capture pass. It is never
 * linked to a screen (so FrameEnd never transfers it) and has no ownership
 * of its colour or depth memory. */
static C3D_RenderTarget s_rt;
static kj_target s_cap_target;

bool kj_capture_init(void) {
    memset(s_slots, 0, sizeof(s_slots));
    memset(&s_scratch, 0, sizeof(s_scratch));
    memset(&s_rt, 0, sizeof(s_rt));
    memset(&s_cap_target, 0, sizeof(s_cap_target));
    s_scratch_ready = false;
    s_depth = NULL;
    s_in = NULL;
    s_use_clock = 0;
    s_logged = 0;
    return true;
}

void kj_capture_exit(void) {
    for (unsigned i = 0; i < CAP_BANK_COUNT; ++i) {
        cap_slot *s = &s_slots[i];
        if (s->allocated) {
            C3D_TexDelete(&s->tex[0]);
            C3D_TexDelete(&s->tex[1]);
        }
    }
    if (s_scratch_ready) {
        C3D_TexDelete(&s_scratch);
        s_scratch_ready = false;
    }
    if (s_depth != NULL) {
        vramFree(s_depth);
        s_depth = NULL;
    }
    memset(s_slots, 0, sizeof(s_slots));
}

void kj_capture_begin_frame(const kj_frame_input *in) {
    s_in = in;
    ++s_use_clock;
}

static void log_once(const char *what, unsigned bank, unsigned value) {
    if (s_logged < CAP_LOG_MAX) {
        ++s_logged;
        kj_log("[capture] %s bank %c (%u)", what, (char)('A' + (int)bank), value);
    }
}

/* ---------------------------------------------------------- GPU helpers */

static void set_cap_xform(int width, int height) {
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_xform(), 2.0f / (float)width, -1.0f,
                  -2.0f / (float)height, 1.0f);
}

static void set_uvscale(const C3D_Tex *tex) {
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(), 1.0f / ((float)tex->width * 16.0f),
                  -1.0f / ((float)tex->height * 16.0f), 0.0f, 1.0f);
}

static bool begin_target(C3D_Tex *tex, int cap_w, int cap_h, bool full, uint8_t color_mask) {
    memset(&s_rt, 0, sizeof(s_rt));
    C3D_FrameBufTex(&s_rt.frameBuf, tex, (GPU_TEXFACE)GPU_TEX_2D, 0);
    s_rt.frameBuf.depthBuf = s_depth;
    s_rt.frameBuf.depthFmt = GPU_RB_DEPTH24_STENCIL8;
    s_rt.frameBuf.depthMask = 0x3;
    s_rt.frameBuf.colorMask = color_mask;
    if (!C3D_FrameDrawOn(&s_rt)) {
        return false;
    }
    if (full) {
        C3D_SetViewport(0, 0, CAP_TEX_W, CAP_TEX_H);
    } else {
        C3D_SetViewport(0, CAP_TEX_H - cap_h, cap_w, cap_h);
    }
    kj_gpu_scissor_off();
    kj_gpu_invalidate();
    return true;
}

static void pass_state(bool add_blend) {
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
    if (add_blend) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ONE);
    } else {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    }
}

static void tev_texture_constant(uint32_t rgba) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);

    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_TexEnvColor(env, rgba);
    for (int i = 1; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
}

/* One axis-aligned quad in DS pixels (x right, y down) with explicit
 * texel-unit UVs. Caller set the capture xform and uvscale. */
static bool draw_quad(int x1, int y1, int u1, int v1, int x0, int y0, int u0, int v0, uint8_t r,
                      uint8_t g, uint8_t b, uint8_t a) {
    uint32_t first;
    kj_v2d *v = kj_gpu_quads_alloc(1, &first);

    if (v == NULL) {
        return false;
    }
    v[0] = (kj_v2d){(int16_t)x0, (int16_t)y0, (int16_t)u0, (int16_t)v0, r, g, b, a};
    v[1] = (kj_v2d){(int16_t)x1, (int16_t)y0, (int16_t)u1, (int16_t)v0, r, g, b, a};
    v[2] = (kj_v2d){(int16_t)x0, (int16_t)y1, (int16_t)u0, (int16_t)v1, r, g, b, a};
    v[3] = (kj_v2d){(int16_t)x1, (int16_t)y1, (int16_t)u1, (int16_t)v1, r, g, b, a};
    kj_gpu_draw_quads(first, 1);
    return true;
}

static void clear_region(int cap_w, int cap_h, bool full) {
    kj_gpu_use_program(KJ_PROGRAM_2D_CAP);
    set_cap_xform(full ? CAP_TEX_W : cap_w, full ? CAP_TEX_H : cap_h);
    pass_state(false);
    kj_gpu_tev_vertex_color();
    (void)draw_quad(full ? CAP_TEX_W : 256, full ? CAP_TEX_H : 192, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* Copy a direct-colour texture (already tiled RGBA5551) into a capture
 * target that is bound and has its viewport set. */
static void blit_texture(const C3D_Tex *src, int cap_w, int cap_h, bool full) {
    kj_gpu_use_program(KJ_PROGRAM_2D_CAP);
    set_cap_xform(full ? CAP_TEX_W : cap_w, full ? CAP_TEX_H : cap_h);
    pass_state(false);
    C3D_TexSetWrap((C3D_Tex *)src, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    kj_gpu_bind_texture_force(0, (C3D_Tex *)src);
    set_uvscale(src);
    tev_texture_constant(0xFFFFFFFFu);
    const int rw = full ? CAP_TEX_W : cap_w;
    const int rh = full ? CAP_TEX_H : cap_h;
    (void)draw_quad(rw, rh, rw * 16, rh * 16, 0, 0, 0, 0, 255, 255, 255, 255);
}

/* Source A or B weighted by EVA/EVB over the transparent-cleared target. */
static void blend_texture(const C3D_Tex *src, int cap_w, int cap_h, uint32_t weight16) {
    uint32_t w = (weight16 * 255u + 8u) / 16u;

    if (w > 255u) {
        w = 255u;
    }
    kj_gpu_use_program(KJ_PROGRAM_2D_CAP);
    set_cap_xform(cap_w, cap_h);
    pass_state(true);
    C3D_TexSetWrap((C3D_Tex *)src, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    kj_gpu_bind_texture_force(0, (C3D_Tex *)src);
    set_uvscale(src);
    tev_texture_constant(w | (w << 8) | (w << 16) | (255u << 24));
    (void)draw_quad(cap_w, cap_h, cap_w * 16, cap_h * 16, 0, 0, 0, 0, 255, 255, 255, 255);
}

static int pow2_at_least(int v) {
    int p = 8;

    while (p < v) {
        p <<= 1;
    }
    return p;
}

/* --------------------------------------------------------------- slots */

static uint32_t bank_latest(const kj_frame_input *in, uint32_t lcdc_offset, uint32_t bank_size) {
    if (in == NULL || in->mem == NULL || in->mem->lcdc_vram == NULL) {
        return KJ_VRAM_UNWATCHED;
    }
    if (lcdc_offset + bank_size > 0xA4000u) {
        return KJ_VRAM_UNWATCHED;
    }
    return kj_vram_watch_latest(in->mem->lcdc_vram + lcdc_offset, bank_size);
}

static bool ensure_textures(cap_slot *s) {
    if (s->allocated) {
        return true;
    }
    if (s_depth == NULL) {
        s_depth = vramAlloc(CAP_DEPTH_BYTES);
        if (s_depth == NULL) {
            return false;
        }
    }
    if (!C3D_TexInitVRAM(&s->tex[0], CAP_TEX_W, CAP_TEX_H, GPU_RGBA5551) ||
        !C3D_TexInitVRAM(&s->tex[1], CAP_TEX_W, CAP_TEX_H, GPU_RGBA5551)) {
        if (s->tex[0].data != NULL) {
            C3D_TexDelete(&s->tex[0]);
        }
        memset(&s->tex[0], 0, sizeof(s->tex[0]));
        memset(&s->tex[1], 0, sizeof(s->tex[1]));
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        C3D_TexSetFilter(&s->tex[i], GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&s->tex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    }
    s->allocated = true;
    return true;
}

/* Fill a capture texture's untouched region from the bank's LCDC bytes. */
static void init_capture_texture(C3D_Tex *dst, const kj_frame_input *in, uint8_t bank,
                                 uint32_t lcdc_offset, uint32_t bank_size) {
    C3D_Tex *upload = NULL;

    if (in != NULL && in->mem != NULL && in->mem->lcdc_vram != NULL && bank_size == 0x20000u &&
        lcdc_offset + bank_size <= 0xA4000u) {
        upload = kj_bitmap_direct_tex(in->mem->lcdc_vram + lcdc_offset, bank_size, CAP_TEX_W,
                                      CAP_TEX_H, CAP_TEX_W, CAP_TEX_H, NULL);
    }
    if (!begin_target(dst, CAP_TEX_W, CAP_TEX_H, true, 0xFu)) {
        return;
    }
    if (upload != NULL) {
        blit_texture(upload, CAP_TEX_W, CAP_TEX_H, true);
    } else {
        kj_g2d_note_unsupported();
        log_once("capture seed image unavailable", bank, lcdc_offset);
        clear_region(CAP_TEX_W, CAP_TEX_H, true);
    }
}

/* Make slot `s` ready to receive a capture of this geometry. Returns false
 * on allocation failure. Re-initialises both textures from the bank's CPU
 * bytes when the geometry changed, the slot had no fresh capture, or the
 * CPU wrote the bank since the captured result. */
static bool slot_prepare(cap_slot *s, uint8_t bank, const kj_frame_input *in, uint32_t lcdc_offset,
                         uint32_t bank_size, int width, int height, uint32_t write_ofs) {
    const bool same_geom = s->allocated && s->write_ofs == write_ofs && s->width == width &&
                           s->height == height && s->lcdc_offset == lcdc_offset &&
                           s->bank_size == bank_size;
    bool reinit = !same_geom || !s->valid;
    uint32_t latest = bank_latest(in, lcdc_offset, bank_size);

    if (!reinit && s->valid && kj_capture_stale(s->stamp, latest)) {
        reinit = true;
        kj_g2d_note_capture_stale();
        log_once("bank written after capture; stale result dropped", bank, latest);
    }
    if (!ensure_textures(s)) {
        return false;
    }
    if (reinit) {
        s->valid = false;
        init_capture_texture(&s->tex[0], in, bank, lcdc_offset, bank_size);
        init_capture_texture(&s->tex[1], in, bank, lcdc_offset, bank_size);
    }
    s->bank = bank;
    s->write_ofs = write_ofs;
    s->width = width;
    s->height = height;
    s->lcdc_offset = lcdc_offset;
    s->bank_size = bank_size;
    return true;
}

static bool scratch_ready(void) {
    if (s_scratch_ready) {
        return true;
    }
    if (s_depth == NULL) {
        s_depth = vramAlloc(CAP_DEPTH_BYTES);
        if (s_depth == NULL) {
            return false;
        }
    }
    if (!C3D_TexInitVRAM(&s_scratch, CAP_TEX_W, CAP_TEX_H, GPU_RGBA5551)) {
        return false;
    }
    C3D_TexSetFilter(&s_scratch, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&s_scratch, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    s_scratch_ready = true;
    return true;
}

static void set_cap_target(int width, int height) {
    memset(&s_cap_target, 0, sizeof(s_cap_target));
    s_cap_target.rt = &s_rt;
    s_cap_target.width = width;
    s_cap_target.height = height;
    s_cap_target.scale = 1.0f;
    s_cap_target.offset_x = 0.0f;
    s_cap_target.world.mode = KJ_FIELD_SCALE_LEGACY;
    s_cap_target.world.surface_w = width;
    s_cap_target.world.surface_h = height;
    s_cap_target.world.world_w = 256;
    s_cap_target.world.world_h = 192;
    s_cap_target.world.scale = 1.0f;
    s_cap_target.world.offset_x = 0.0f;
    s_cap_target.world.offset_y = 0.0f;
    s_cap_target.world.backing_w = CAP_TEX_W;
    s_cap_target.world.backing_h = CAP_TEX_H;
    s_cap_target.unrotated = true;
}

/* Source B: the captured front texture of the read bank when it matches, or
 * a CPU upload from that bank's bytes at the read offset. */
static C3D_Tex *source_b_tex(const kj_frame_input *in, uint8_t read_bank, uint32_t read_ofs,
                             int width, int height) {
    const int tex_h = pow2_at_least(height);

    if (read_bank < CAP_BANK_COUNT) {
        C3D_Tex *cap = kj_capture_texture(read_bank, read_ofs, true, width, height);
        if (cap != NULL) {
            return cap;
        }
    }
    if (in == NULL || in->mem == NULL || in->mem->lcdc_vram == NULL || read_bank >= 4u) {
        return NULL;
    }
    const uint32_t lcdc_off = in->banks[read_bank].lcdc_offset;
    const uint32_t bank_size = in->banks[read_bank].size;
    const uint32_t bytes = (uint32_t)width * (uint32_t)height * 2u;
    if (read_ofs > bank_size || bytes > bank_size - read_ofs || lcdc_off + bank_size > 0xA4000u) {
        return NULL;
    }
    return kj_bitmap_direct_tex(in->mem->lcdc_vram + lcdc_off + read_ofs, bytes, width, height,
                                width, tex_h, NULL);
}

/* --------------------------------------------------------------- run */

static void run_capture(const kj_frame_input *in, const kj_frame_capture *fc) {
    kj_capture_reg reg;

    if (!kj_capture_decode(fc->reg, &reg)) {
        return;
    }
    const uint8_t bank = (uint8_t)(fc->dst_bank & 3u);
    const uint32_t lcdc_off = fc->dst_lcdc_offset;
    const uint32_t bank_size = fc->dst_size;
    const bool uses_b = reg.mode == 1u || reg.mode >= 2u;
    if (uses_b && reg.src_b != 0u) {
        /* Source B = main memory FIFO is not modelled. */
        kj_g2d_note_unsupported();
        log_once("source B main-memory FIFO unsupported", bank, reg.raw);
        return;
    }
    if (bank_size == 0u || lcdc_off + bank_size > 0xA4000u) {
        kj_g2d_note_unsupported();
        log_once("destination bank range invalid", bank, lcdc_off);
        return;
    }
    cap_slot *s = &s_slots[bank];
    if (!slot_prepare(s, bank, in, lcdc_off, bank_size, reg.width, reg.height, reg.write_ofs)) {
        kj_g2d_note_unsupported();
        log_once("cannot allocate capture textures", bank, 0);
        return;
    }
    const bool need_scratch = reg.mode >= 2u;
    if (need_scratch && !scratch_ready()) {
        kj_g2d_note_unsupported();
        log_once("cannot allocate source A scratch", bank, 0);
        return;
    }
    const uint32_t back = s->front ^ 1u;
    const int w = reg.width;
    const int h = reg.height;
    C3D_Tex *btex = NULL;

    if (uses_b && (reg.mode == 1u || reg.evb > 0u)) {
        const uint32_t dc = (uint32_t)in->mem->io[0] | ((uint32_t)in->mem->io[1] << 8) |
                            ((uint32_t)in->mem->io[2] << 16) | ((uint32_t)in->mem->io[3] << 24);
        const uint8_t read_bank = (uint8_t)((dc >> 18) & 3u);
        const uint32_t read_ofs = ((dc >> 16) & 3u) == 2u ? 0u : reg.read_ofs;
        btex = source_b_tex(in, read_bank, read_ofs, w, h);
        if (btex == NULL) {
            kj_g2d_note_unsupported();
            log_once("source B unavailable", read_bank, read_ofs);
            if (reg.mode == 1u) {
                return;
            }
            /* In a blend mode the missing B contribution is zero, as a
             * transparent bank read would be; it was counted above. */
        }
    }

    if (reg.mode == 0u) {
        if (!begin_target(&s->tex[back], w, h, false, 0xFu)) {
            return;
        }
        set_cap_target(w, h);
        kj_g2d_capture_source(in, &s_cap_target, reg.src_a != 0u);
    } else {
        if (need_scratch) {
            if (!begin_target(&s_scratch, w, h, false, 0xFu)) {
                return;
            }
            set_cap_target(w, h);
            kj_g2d_capture_source(in, &s_cap_target, reg.src_a != 0u);
        }
        if (!begin_target(&s->tex[back], w, h, false, 0xFu)) {
            return;
        }
        if (reg.mode == 1u) {
            if (btex != NULL) {
                blit_texture(btex, w, h, false);
            }
        } else {
            clear_region(w, h, false);
            if (reg.eva > 0u && s_scratch_ready) {
                blend_texture(&s_scratch, w, h, reg.eva);
            }
            if (reg.evb > 0u && btex != NULL) {
                blend_texture(btex, w, h, reg.evb);
            }
        }
    }
    s->stamp = kj_vram_watch_now();
    s->front = back;
    s->valid = true;
    s->reg = fc->reg;
    s->last_used = s_use_clock;
    kj_g2d_note_capture_frame();
    kj_gpu_invalidate();
}

void kj_capture_run(const kj_frame_input *in) {
    if (in == NULL || in->capture.active == 0u) {
        return;
    }
    s_in = in;
    run_capture(in, &in->capture);
}

/* ------------------------------------------------------------ lookup */

C3D_Tex *kj_capture_texture(uint8_t bank, uint32_t base_ofs, bool direct_fmt, int consumer_width,
                            int consumer_height) {
    if (bank >= CAP_BANK_COUNT || !direct_fmt) {
        return NULL;
    }
    cap_slot *s = &s_slots[bank];
    if (!s->valid || s->width != consumer_width ||
        (s->width != CAP_TEX_W && consumer_height > s->height)) {
        return NULL;
    }
    const uint32_t latest = bank_latest(s_in, s->lcdc_offset, s->bank_size);
    if (kj_capture_stale(s->stamp, latest)) {
        s->valid = false;
        kj_g2d_note_capture_stale();
        log_once("bank written after capture; stale result dropped", bank, latest);
        return NULL;
    }
    const kj_capture_desc desc = {
        s->bank, s->write_ofs, (uint32_t)s->width * (uint32_t)s->height * 2u, s->width, s->height};
    if (!kj_capture_range_matches(&desc, bank, base_ofs, direct_fmt, consumer_width,
                                  consumer_height)) {
        /* A fresh capture exists for this bank but the consumer's range is
         * packed differently; its CPU fallback cannot contain the captured
         * bytes, so say so rather than substituting silently. */
        kj_g2d_note_unsupported();
        log_once("fresh capture range does not match consumer", bank, base_ofs);
        return NULL;
    }
    s->last_used = s_use_clock;
    return &s->tex[s->front];
}

bool kj_capture_current_desc(const kj_frame_input *in, uint8_t bank, kj_capture_desc *out) {
    (void)in;
    if (bank >= CAP_BANK_COUNT || !s_slots[bank].valid) {
        return false;
    }
    const cap_slot *s = &s_slots[bank];
    out->bank = s->bank;
    out->write_ofs = s->write_ofs;
    out->length = (uint32_t)s->width * (uint32_t)s->height * 2u;
    out->width = s->width;
    out->height = s->height;
    return true;
}
