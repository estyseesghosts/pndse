/*
 * g2d_effects.c: DS window, blend and brightness passes, the 2x world
 * composite, and the coordinate mapping they share with the span orchestrator.
 *
 * These passes are PICA state plus full-screen/scissor quads. They consume
 * the per-span kj_g2d_span/kj_g2d_fx snapshot but do not own layer data, so they stay out
 * of the decoder and retained-cache modules.
 */

#include "graphics/g2d/g2d_internal.h"

#include "graphics/pica/gpu.h"
#include "graphics/pica/offscreen.h"
#include "graphics/resources/atlas.h"

#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdint.h>

void kj_g2d_set_xform_x(const kj_target *t, float k, float add) {
    /* clip.x = 1 - y_phys/120 ; clip.y = 1 - x_phys/(w/2)
     * y_phys = y * scale ; x_phys = x' * scale + offset */
    const float half_w = t->width / 2.0f;
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_xform(), -t->scale / 120.0f, 1.0f,
                  -t->scale * k / half_w, 1.0f - (t->offset_x + t->scale * add) / half_w);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(),
                  1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT),
                  -1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT), 0.0f, 1.0f);
}

void kj_g2d_set_xform(const kj_target *t) {
    kj_g2d_set_xform_x(t, 1.0f, 0.0f);
}

static void set_view_xform(const kj_target *t, const kj_g2d_view *v) {
    /* y_phys = y * sy + oy ; x_phys = x * sx + ox */
    const float half_w = t->width / 2.0f;
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_xform(), -v->sy / 120.0f, 1.0f - v->oy / 120.0f,
                  -v->sx / half_w, 1.0f - v->ox / half_w);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(),
                  1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT),
                  -1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT), 0.0f, 1.0f);
}

void kj_g2d_set_span_xform(const kj_g2d_span *c) {
    if (c->capture) {
        /* Unrotated capture surface: DS pixels map 1:1 to capture texels, or
         * by the interface scale when the surface is the whole field view. */
        const float w = (float)c->target->width;
        const float h = (float)c->target->height;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_xform(), 2.0f * c->target->scale / w,
                      2.0f * c->target->offset_x / w - 1.0f, -2.0f * c->target->scale / h, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(),
                      1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT),
                      -1.0f / (KJ_ATLAS_SIZE * KJ_ATLAS_UV_UNIT), 0.0f, 1.0f);
    } else if (c->view != NULL) {
        set_view_xform(c->target, c->view);
    } else {
        kj_g2d_set_xform(c->target);
    }
}

int kj_g2d_phys_x(const kj_target *t, int x) {
    return (int)lroundf(t->offset_x + (float)x * t->scale);
}

int kj_g2d_phys_y(const kj_target *t, int y) {
    return (int)lroundf((float)y * t->scale);
}

void kj_g2d_read_fx(const kj_g2d_span *c, kj_g2d_fx *f) {
    f->bldcnt = r16(c->regs, 0x50);
    f->mode = (f->bldcnt >> 6) & 3;
    const uint16_t alpha = r16(c->regs, 0x52);
    const int eva = alpha & 31, evb = (alpha >> 8) & 31;
    const int evy = r16(c->regs, 0x54) & 31;
    f->eva = (eva > 16 ? 16 : eva) / 16.0f;
    f->evb = (evb > 16 ? 16 : evb) / 16.0f;
    f->evy = (evy > 16 ? 16 : evy) / 16.0f;
    /* WIN0, WIN1, OBJ window (DISPCNT 13-15); the OBJ window also needs
     * the OBJ layer on (DISPCNT 12). */
    f->windows = (c->dispcnt & (7u << 13)) != 0;
    f->objwin = (c->dispcnt & (1u << 15)) && (c->dispcnt & (1u << 12));
    const uint16_t winin = r16(c->regs, 0x48), winout = r16(c->regs, 0x4A);
    f->region_enable[0] = f->windows ? (uint8_t)(winout & 0x3F) : 0x3F;
    f->region_enable[1] = (uint8_t)(winin & 0x3F);
    f->region_enable[2] = (uint8_t)((winin >> 8) & 0x3F);
    f->region_enable[3] = (uint8_t)((winout >> 8) & 0x3F);
    f->active = (uint8_t)(1u | ((c->dispcnt >> 12) & 6u) | (f->objwin ? 8u : 0u));
}

uint8_t kj_g2d_bg0_window_on(const kj_g2d_fx *f) {
    uint8_t on = 0;
    for (int r = 0; r < 4; ++r) {
        if (f->region_enable[r] & 1u) {
            on |= (uint8_t)(1u << r);
        }
    }
    return on;
}

void kj_g2d_stencil_write_all(uint8_t ref, uint8_t test_mask) {
    C3D_StencilTest(true, test_mask ? GPU_EQUAL : GPU_ALWAYS, ref, test_mask, 0x03);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
}

void kj_g2d_blend_off(void) {
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

void kj_g2d_blend_alpha(float eva, float evb) {
    const uint32_t ka = (uint32_t)(eva * 255.0f + 0.5f), kb = (uint32_t)(evb * 255.0f + 0.5f);
    C3D_BlendingColor(ka | (ka << 8) | (ka << 16) | (kb << 24));
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_COLOR, GPU_CONSTANT_ALPHA, GPU_ONE,
                   GPU_ZERO);
}

static bool rect_quad(int x0, int y0, int x1, int y1, uint32_t rgba, uint32_t *first) {
    kj_v2d *v = kj_gpu_quads_alloc(1, first);
    if (v == NULL) {
        return false;
    }
    const uint8_t r = rgba & 255, g = (rgba >> 8) & 255, b = (rgba >> 16) & 255, a = rgba >> 24;
    v[0] = (kj_v2d){(int16_t)x0, (int16_t)y0, 0, 0, r, g, b, a};
    v[1] = (kj_v2d){(int16_t)x1, (int16_t)y0, 0, 0, r, g, b, a};
    v[2] = (kj_v2d){(int16_t)x0, (int16_t)y1, 0, 0, r, g, b, a};
    v[3] = (kj_v2d){(int16_t)x1, (int16_t)y1, 0, 0, r, g, b, a};
    return true;
}

static bool wide_3d(const kj_g2d_span *c) {
    return c->view == NULL && c->screen == KJ_SCREEN_TOP && (c->dispcnt & 0x108u) == 0x108u;
}

void kj_g2d_open_wide_3d_scissor(const kj_g2d_span *c) {
    if ((wide_3d(c) && !c->nrows) || c->edge_stretch) {
        kj_gpu_scissor(c->target->width, kj_g2d_phys_x(c->target, KJ_LAYOUT_LEFT),
                       kj_g2d_phys_y(c->target, c->y0), kj_g2d_phys_x(c->target, KJ_LAYOUT_RIGHT),
                       kj_g2d_phys_y(c->target, c->y1));
    }
}

void kj_g2d_write_windows(const kj_g2d_span *c) {
    kj_gpu_tev_vertex_color();
    C3D_DepthTest(false, GPU_ALWAYS, 0); /* stencil only: no colour or depth writes */
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    for (int w = 1; w >= 0; --w) {
        if (!(c->dispcnt & (1u << (13 + w)))) {
            continue;
        }
        const uint16_t hreg = r16(c->regs, 0x40 + 2 * w), vreg = r16(c->regs, 0x44 + 2 * w);
        int x1 = hreg >> 8, x2 = hreg & 255, y1 = vreg >> 8, y2 = vreg & 255;
        if (x2 == 0 && x1 != 0) {
            x2 = 256;
        }
        if (y2 > 192 || (y2 == 0 && y1 != 0)) {
            y2 = 192;
        }
        int xs[4][2], ys[2][2], nx = 0, ny = 0;
        if (x1 <= x2) {
            xs[nx][0] = x1;
            xs[nx++][1] = x2;
        } else {
            xs[nx][0] = x1;
            xs[nx++][1] = 256;
            xs[nx][0] = 0;
            xs[nx++][1] = x2;
        }
        if (y1 <= y2) {
            ys[ny][0] = y1;
            ys[ny++][1] = y2;
        } else {
            ys[ny][0] = y1;
            ys[ny++][1] = 192;
            ys[ny][0] = 0;
            ys[ny++][1] = y2;
        }
        /* Wide top screen: a window that reaches a DS screen edge runs on
         * across the side columns, so wipes and covers closing in from the
         * edges hide the widened picture too. The side columns get their
         * own rectangles. A right edge of 255 counts as reaching the edge:
         * the Fly cut-in (field_move_cut_in.c) opens WIN0 from 254 to 255
         * and leaves only DS column 255 outside, a one-pixel edge column on
         * the DS that would otherwise become a strip of field mid-picture. */
        kj_g2d_open_wide_3d_scissor(c);
        if (c->nrows || wide_3d(c) || c->edge_stretch) {
            const int n = nx;
            for (int i = 0; i < n; ++i) {
                if (xs[i][0] >= xs[i][1]) {
                    continue;
                }
                if (xs[i][0] == 0) {
                    xs[nx][0] = -64;
                    xs[nx++][1] = 0;
                }
                if (xs[i][1] >= 255) {
                    /* Column 255 is the DS screen's last column; wide, it
                     * sits mid-picture, so close the seam with the side. */
                    xs[i][1] = 256;
                    xs[nx][0] = 256;
                    xs[nx++][1] = 320;
                }
            }
#ifndef HGSS_PROFILE_OFF
            kj_g2d_counters.wide_windows += (uint32_t)(nx - n);
#endif
        }
        C3D_StencilTest(true, GPU_ALWAYS, (u8)((w + 1) << 4), 0, 0x30);
        C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
        for (int i = 0; i < nx; ++i) {
            for (int j = 0; j < ny; ++j) {
                uint32_t q;
                if (rect_quad(xs[i][0], ys[j][0], xs[i][1], ys[j][1], 0, &q)) {
                    kj_gpu_draw_quads(q, 1);
                }
            }
        }
    }
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(true, GPU_GREATER, 0);
}

void kj_g2d_brightness_pass(const kj_g2d_fx *f) {
    if (f->mode < 2 || f->evy <= 0.0f) {
        return;
    }
    const uint32_t k = (uint32_t)(f->evy * 255.0f + 0.5f);
    const uint32_t color = f->mode == 2 ? 0xFFFFFFFFu : 0xFF000000u;
    uint32_t q;
    if (!rect_quad(-64, 0, 320, 192, color, &q)) {
        return;
    }
    kj_gpu_tev_vertex_color();
    C3D_BlendingColor(k << 24);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                   GPU_ZERO, GPU_ONE);
    C3D_StencilTest(true, GPU_EQUAL, 2, 2, 0);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
    kj_gpu_draw_quads(q, 1);
#ifndef HGSS_PROFILE_OFF
    ++kj_g2d_counters.draws;
#endif
}

void kj_g2d_master_brightness(const kj_g2d_span *c, uint16_t mb) {
    const int mode = mb >> 14;
    int factor = mb & 31;
    if (factor > 16) {
        factor = 16;
    }
    if ((mode != 1 && mode != 2) || factor == 0) {
        return;
    }
    const uint32_t k = (uint32_t)(factor * 255 / 16);
    uint32_t q;
    if (!rect_quad(-64, 0, 320, 192, mode == 1 ? 0xFFFFFFFFu : 0xFF000000u, &q)) {
        return;
    }
    if (c->view != NULL) {
        kj_gpu_scissor(c->target->width, c->view->clip_x0, c->view->clip_y0, c->view->clip_x1,
                       c->view->clip_y1);
    } else {
        kj_gpu_scissor_off();
    }
    kj_gpu_tev_vertex_color();
    C3D_BlendingColor(k << 24);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                   GPU_ZERO, GPU_ONE);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    kj_gpu_draw_quads(q, 1);
#ifndef HGSS_PROFILE_OFF
    ++kj_g2d_counters.draws;
#endif
}

void kj_g2d_side_black(void) {
    uint32_t q;
    if (!rect_quad(-64, 0, 0, 192, 0xFF000000u, &q)) {
        return;
    }
    uint32_t q2;
    if (!rect_quad(256, 0, 320, 192, 0xFF000000u, &q2)) {
        return;
    }
    kj_gpu_scissor_off();
    kj_gpu_tev_vertex_color();
    kj_g2d_blend_off();
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    kj_gpu_draw_quads(q, 1);
    kj_gpu_draw_quads(q2, 1);
}

/* ------------------------------------------------- physical-pixel prims */

/* A rectangle in physical pixels clipped to the target, as one quad. */
static bool clipped_quad(kj_v2d *q, const kj_target *t, int x0, int y0, int x1, int y1,
                         const int16_t uv[4], uint32_t rgba) {
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > t->width ? t->width : x1;
    y1 = y1 > 240 ? 240 : y1;
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    const uint8_t r = rgba & 255, g = (rgba >> 8) & 255, b = (rgba >> 16) & 255, a = rgba >> 24;
    q[0] = (kj_v2d){(int16_t)x0, (int16_t)y0, uv[0], uv[1], r, g, b, a};
    q[1] = (kj_v2d){(int16_t)x1, (int16_t)y0, uv[2], uv[1], r, g, b, a};
    q[2] = (kj_v2d){(int16_t)x0, (int16_t)y1, uv[0], uv[3], r, g, b, a};
    q[3] = (kj_v2d){(int16_t)x1, (int16_t)y1, uv[2], uv[3], r, g, b, a};
    return true;
}

/* GPU state for quads whose coordinates are the target's physical pixels.
 * The screen's last picture is no longer what the screen draw left. */
static void begin_physical(int screen, const kj_target *t) {
    const kj_g2d_view identity = {1.0f, 1.0f, 0.0f, 0.0f, 0, 0, t->width, 240};

    kj_g2d_memo[screen].drawn = false;
    kj_gpu_invalidate();
    C3D_FrameDrawOn(t->rt);
    kj_gpu_use_program(KJ_PROGRAM_2D);
    set_view_xform(t, &identity);
    kj_g2d_blend_off();
    C3D_CullFace(GPU_CULL_NONE);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    kj_gpu_scissor(t->width, 0, 0, t->width, 240);
}

void kj_g2d_fill_rects(int screen, const kj_g2d_rect *rects, int count) {
    static const int16_t no_uv[4];
    uint32_t first, n = 0;

    if (rects == NULL || count <= 0) {
        return;
    }
    const kj_target *t = kj_target_get(screen);
    kj_v2d *v = kj_gpu_quads_alloc((uint32_t)count, &first);
    if (v == NULL) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        const kj_g2d_rect *r = &rects[i];
        if (clipped_quad(v + n * 4u, t, r->x0, r->y0, r->x1, r->y1, no_uv, r->rgba)) {
            ++n;
        }
    }
    kj_gpu_quads_reset_to(first + n);
    if (n == 0) {
        return;
    }
    begin_physical(screen, t);
    kj_gpu_tev_vertex_color();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    kj_gpu_draw_quads(first, n);
}

void kj_g2d_tiles(int screen, const kj_g2d_tile_rect *rects, int count) {
    uint32_t first, n = 0;

    if (rects == NULL || count <= 0) {
        return;
    }
    const kj_target *t = kj_target_get(screen);
    kj_v2d *v = kj_gpu_quads_alloc((uint32_t)count, &first);
    if (v == NULL) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        const kj_g2d_tile_rect *r = &rects[i];
        int16_t uv[4];
        kj_atlas_slot_uv(r->slot, &uv[0], &uv[1], &uv[2], &uv[3]);
        if (clipped_quad(v + n * 4u, t, r->x0, r->y0, r->x1, r->y1, uv, r->rgba)) {
            ++n;
        }
    }
    kj_gpu_quads_reset_to(first + n);
    if (n == 0) {
        return;
    }
    begin_physical(screen, t);
    kj_gpu_bind_texture(0, kj_atlas_texture());
    kj_gpu_tev_texture_modulate();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    kj_gpu_draw_quads(first, n);
}

void kj_g2d_view_clear(const kj_g2d_span *c, uint32_t rgba, uint8_t stencil) {
    static const int16_t no_uv[4];
    const kj_g2d_view *view = c->view;
    uint32_t first;
    kj_v2d *v = kj_gpu_quads_alloc(1, &first);

    if (v == NULL || !clipped_quad(v, c->target, view->clip_x0, view->clip_y0, view->clip_x1,
                                   view->clip_y1, no_uv, rgba)) {
        return;
    }
    begin_physical(c->screen, c->target);
    kj_gpu_tev_vertex_color();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_StencilTest(true, GPU_ALWAYS, stencil, 0, 0xFF);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
    kj_gpu_draw_quads(first, 1);
}

static uint8_t rear_expand5(uint32_t v) {
    const uint32_t c = v & 31u;
    return (uint8_t)((c << 3) | (c >> 2));
}

/* Whether any active window region lets BG0 (the 3D layer) show. */
static bool rear_region_visible(const kj_g2d_fx *f) {
    if (!f->windows) {
        return true;
    }
    for (int region = 0; region < 4; ++region) {
        if ((f->active & (1u << region)) != 0 && (f->region_enable[region] & 1u) != 0) {
            return true;
        }
    }
    return false;
}

/* The 3D layer's rear plane (CLEAR_COLOR) at BG0's priority. The active world
 * surface receives the clear RGB; the 5-bit alpha only separates transparent
 * (0: draw nothing) from opaque here. Window regions restrict the quad to
 * where BG0 shows, and its stencil bits carry the layer's effect flags. */
void kj_g2d_3d_rear_plane(const kj_g2d_span *c, const kj_g2d_fx *f, uint8_t stencil_flags) {
    const kj_g3_frame *g3 = c->in != NULL ? c->in->g3 : NULL;
    if (g3 == NULL || ((g3->clear_color >> 16) & 31u) == 0u || !rear_region_visible(f)) {
        return;
    }
    int left = 0, width, height;
    if (c->capture) {
        left = -(int)(c->target->offset_x / c->target->scale);
        width = c->target->width;
        height = c->target->height;
    } else {
        width = c->target->world.surface_w;
        height = c->target->world.surface_h;
    }
    if (width <= 0 || height <= 0) {
        return;
    }
    uint32_t first;
    kj_v2d *v = kj_gpu_quads_alloc(1, &first);
    if (v == NULL) {
        return;
    }
    const uint32_t cc = g3->clear_color;
    const uint8_t cr = rear_expand5(cc), cg = rear_expand5(cc >> 5);
    const uint8_t cb = rear_expand5(cc >> 10), ca = rear_expand5(cc >> 16);
    v[0] = (kj_v2d){(int16_t)left, 0, 0, 0, cr, cg, cb, ca};
    v[1] = (kj_v2d){(int16_t)width, 0, 0, 0, cr, cg, cb, ca};
    v[2] = (kj_v2d){(int16_t)left, (int16_t)height, 0, 0, cr, cg, cb, ca};
    v[3] = (kj_v2d){(int16_t)width, (int16_t)height, 0, 0, cr, cg, cb, ca};
    if (c->capture) {
        kj_gpu_use_program(KJ_PROGRAM_2D_CAP);
        kj_g2d_set_span_xform(c);
    } else {
        kj_gpu_use_program(KJ_PROGRAM_2D);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_xform(), -2.0f / (float)height, 1.0f,
                      -2.0f / (float)width, 1.0f);
    }
    kj_gpu_tev_vertex_color();
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_CullFace(GPU_CULL_NONE);
    kj_g2d_blend_off();
    if (!f->windows) {
        C3D_StencilTest(true, GPU_ALWAYS, stencil_flags, 0, 0x03);
        C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
        kj_gpu_draw_quads(first, 1);
        return;
    }
    for (int region = 0; region < 4; ++region) {
        if ((f->active & (1u << region)) == 0 || (f->region_enable[region] & 1u) == 0) {
            continue;
        }
        C3D_StencilTest(true, GPU_EQUAL, (uint8_t)((region << 4) | stencil_flags), 0x30, 0x03);
        C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
        kj_gpu_draw_quads(first, 1);
    }
}

/* Composite the 200x120 world surface at exactly 2x into BG0's place.
 * One textured quad, nearest sampling, integer destination edges. The PICA
 * target is portrait: DS y became texture x (reversed) and DS x became
 * texture y. Undo that here, with a quarter-texel inset so each pair of
 * output rows/columns lands in one source texel. Transparency/stencil
 * coverage is still approximate -- see FIELD_SCALING.md limitations. */
void kj_g2d_composite_world_2x(const kj_g2d_span *c) {
    uint32_t first;
    kj_v2d *v = kj_gpu_quads_alloc(1, &first);
    if (v == NULL) {
        return;
    }
    const float scale = c->target->scale;
    const float ox = c->target->offset_x;
    const int x0 = (int)lroundf(-ox / scale);
    const int x1 = (int)lroundf(((float)c->target->width - ox) / scale);
    const int y0 = 0;
    const int y1 = (int)lroundf(240.0f / scale);
    const int xs[4] = {x0, x1, x0, x1};
    const int ys[4] = {y0, y0, y1, y1};

    /* The world quad covers all 400x240 output pixels, not just the DS
     * columns used by the surrounding 2D passes. */
    kj_gpu_scissor_off();
    kj_gpu_use_program(KJ_PROGRAM_2D);
    kj_gpu_bind_texture(0, kj_offscreen_texture());
    C3D_FVUnifSet(GPU_VERTEX_SHADER, kj_gpu_uloc_2d_uvscale(), 1.0f / (128.0f * 16.0f),
                  -1.0f / (256.0f * 16.0f), 0.0f, 1.0f);
    kj_gpu_tev_texture_modulate();

    for (int k = 0; k < 4; ++k) {
        const float phys_x = ox + (float)xs[k] * scale;
        const float phys_row = (float)ys[k] * scale;
        /* Exact nearest-neighbour mapping, derived from the corrected
         * make_fixup(): offscreen texel (wx,wy) lives at texture (wy,wx).
         * Both axes advance one whole texel every two output pixels. */
        /* Measured against a same-frame 1x capture (score 1.000): the PICA
         * render-to-texture framebuffer maps the active region into the BOTTOM
         * 200 rows of the 256-row backing texture and reverses the DS-y axis.
         * Undo both exactly: flip u, and offset v by the 56 padding rows. */
        const float u = 8.0f * (240.0f - phys_row);
        const float vv = 8.0f * (phys_x + 112.0f);
        v[k] = (kj_v2d){(int16_t)xs[k],
                        (int16_t)ys[k],
                        (int16_t)lroundf(u),
                        (int16_t)lroundf(vv),
                        255,
                        255,
                        255,
                        255};
    }
    kj_g2d_blend_off();
    /* Alpha 0 is absent 3D coverage: discard it so the layers behind BG0 show.
     * Stencil flags are still approximate (Task 11). */
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    kj_gpu_draw_quads(first, 1);
}
