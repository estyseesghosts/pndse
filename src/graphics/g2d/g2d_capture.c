/*
 * g2d_capture.c: source A of DS display capture rendered on the PICA.
 *
 * The capture target is an unrotated 256x256 RGBA5551 surface whose viewport
 * was set by capture.c. This module clears it (depth/stencil by the fill
 * unit, colour by a full-stage quad so RGBA5551 receives exact DS colours)
 * and draws either the composed engine A picture (2D layers, OBJ, 3D, BLDY;
 * no master brightness) or the 3D layer alone.
 */
#include "graphics/g2d/g2d_internal.h"

#include "diagnostics/perf.h"
#include "graphics/g3d/g3d.h"
#include "graphics/pica/gpu.h"
#include "graphics/pica/offscreen.h"

#include <3ds.h>
#include <citro3d.h>
#include <string.h>

static uint8_t exp5(uint32_t v) {
    const uint32_t c = v & 31u;
    return (uint8_t)((c << 3) | (c >> 2));
}

void kj_g2d_capture_source(const kj_frame_input *in, const kj_target *t, bool source_3d_only) {
    const kj_ds_memory *mem = in->mem;
    const uint8_t *io = mem->io + 0;
    kj_g2d_span c;
    const uint32_t dispcnt = r32(io, 0);
    /* The composed screen draws BG0 as 3D only when DISPCNT bit 3 selects
     * it; the 3D-only capture source reads the 3D screen regardless. */
    const bool has_3d = in->g3 != NULL && (source_3d_only || (dispcnt & 8u) != 0u);
    const uint16_t bldcnt = r16(io, 0x50);
    const uint8_t bd_flags =
        (uint8_t)(((bldcnt >> 13) & 1) | ((bldcnt & 0x20) && ((bldcnt >> 6) & 3) >= 2 ? 2 : 0));
    const u32 far_depth = has_3d && kj_g3d_wbuffer() ? 0xFFFFFFu : 0u;
    const u32 clear_depth = ((u32)(source_3d_only ? 0u : bd_flags) << 24) | far_depth;

    memset(&c, 0, sizeof(c));
    c.in = in;
    c.target = t;
    c.screen = KJ_SCREEN_BOTTOM;
    c.engine = 0;
    c.regs = io;
    c.dispcnt = dispcnt;
    c.bg_vram = mem->bg_vram_a;
    c.bg_vram_size = 0x80000u;
    c.obj_vram = mem->obj_vram_a;
    c.obj_vram_size = 0x40000u;
    c.y0 = 0;
    c.y1 = 192;
    c.capture = true;

    C3D_RenderTargetClear(t->rt, C3D_CLEAR_DEPTH, 0, clear_depth);
    kj_gpu_invalidate();
    kj_gpu_use_program(KJ_PROGRAM_2D_CAP);
    kj_g2d_set_span_xform(&c);
    kj_gpu_scissor_off();
    kj_gpu_tev_vertex_color();
    kj_g2d_blend_off();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);

    uint32_t first;
    kj_v2d *v = kj_gpu_quads_alloc(1, &first);
    if (v != NULL) {
        uint8_t r8, g8, b8, a8;
        if (source_3d_only) {
            const uint32_t cc = in->g3 != NULL ? in->g3->clear_color : 0u;
            r8 = exp5(cc);
            g8 = exp5(cc >> 5);
            b8 = exp5(cc >> 10);
            a8 = ((cc >> 16) & 31u) != 0u ? 255u : 0u;
        } else {
            const uint16_t p0 = kj_g2d_pltt_ptr(mem, 0, 0)[0];
            r8 = exp5(p0);
            g8 = exp5(p0 >> 5);
            b8 = exp5(p0 >> 10);
            a8 = 255;
        }
        v[0] = (kj_v2d){0, 0, 0, 0, r8, g8, b8, a8};
        v[1] = (kj_v2d){256, 0, 0, 0, r8, g8, b8, a8};
        v[2] = (kj_v2d){0, 192, 0, 0, r8, g8, b8, a8};
        v[3] = (kj_v2d){256, 192, 0, 0, r8, g8, b8, a8};
        kj_gpu_draw_quads(first, 1);
    }

    if (source_3d_only) {
        if (has_3d) {
            kj_g3d_draw(t, false, 0, 0, 0);
        }
        return;
    }

    /* Composed source A is opaque everywhere (bit 15 set on every captured
     * pixel). Lock alpha writes after the opaque clear so 3D polygon alpha
     * cannot punch holes in the captured picture. */
    t->rt->frameBuf.colorMask = 0x7u;
    C3D_SetFrameBuf(&t->rt->frameBuf);
    kj_g2d_prepared pr;
    kj_g2d_prepare_span(&c, KJ_G2D_ALL_LAYERS, true, &pr);
    bool drew_3d = false;
    kj_g2d_draw_span(&c, &pr, has_3d, &drew_3d);
#ifndef HGSS_PROFILE_OFF
    ++kj_g2d_counters.spans;
#endif
    kj_perf_count(KJ_COUNT_SPANS, 1);
}
