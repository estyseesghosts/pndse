#!/usr/bin/env python3
"""Model tests for the 3D layer's rear plane (CLEAR_COLOR) at BG0 priority.

The production rear_expand5(), rear_region_visible() and
kj_g2d_3d_rear_plane() are extracted from g2d_effects.c and run against a
small stencil model and draw recorder. The checks cover RGB555 expansion,
transparent alpha, empty frames, world surfaces (legacy, 1x, 2x), capture,
BG0 window regions and stencil effect flags. Source checks pin the draw at
BG0's slot in draw_span and the 2x composite's transparent-pixel discard.

Run from the repository root: python tests/native/test_rear_plane.py [--cc gcc]
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
EFFECTS = ROOT / "src/graphics/g2d/g2d_effects.c"
G2D = ROOT / "src/graphics/g2d/g2d.c"


def function(source, signature):
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end]


HARNESS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GPU_EQUAL 1
#define GPU_ALWAYS 2
#define GPU_STENCIL_KEEP 0
#define GPU_STENCIL_REPLACE 1
#define GPU_WRITE_COLOR 1
#define GPU_CULL_NONE 0
#define GPU_VERTEX_SHADER 0
#define KJ_PROGRAM_2D 1
#define KJ_PROGRAM_2D_CAP 2
#define KJ_ATLAS_SIZE 1024
#define KJ_ATLAS_UV_UNIT 16

typedef struct { int16_t x, y, u, v; uint8_t r, g, b, a; } kj_v2d;
typedef struct { int surface_w, surface_h; } kj_world_view;
typedef struct { float sx, sy, ox, oy; } kj_g2d_view;
typedef struct {
    int width, height;
    float scale, offset_x;
    kj_world_view world;
} kj_target;
typedef struct { uint32_t clear_color; uint32_t batch_count; } kj_g3_frame;
typedef struct { const kj_g3_frame *g3; } kj_frame_input;
typedef struct {
    const kj_frame_input *in;
    const kj_target *target;
    const kj_g2d_view *view;
    bool capture;
} kj_g2d_span;
typedef struct {
    bool windows;
    uint8_t region_enable[4];
    uint8_t active;
} kj_g2d_fx;

static kj_v2d s_quad[4];
static unsigned s_alloc_calls, s_draw_calls;
static bool s_alloc_fail;
static int s_program;
static float s_xform[4];
static bool s_xform_set, s_span_xform_called, s_tev_called, s_blend_off;
static int s_depth_func, s_depth_mask, s_alpha_func, s_alpha_ref, s_cull;
static int s_stencil_func, s_stencil_ref, s_stencil_mask, s_stencil_write;
static int s_stencil_pass_op;
static int s_draw_ref[16], s_draw_func[16], s_draw_mask[16], s_draw_write[16];
static int s_draw_op[16];
static unsigned s_region_writes[4];
static int s_region_stencil[4];

static void reset(void) {
    memset(s_quad, 0, sizeof(s_quad));
    s_alloc_calls = s_draw_calls = 0;
    s_alloc_fail = false;
    s_program = 0;
    memset(s_xform, 0, sizeof(s_xform));
    s_xform_set = s_span_xform_called = s_tev_called = s_blend_off = false;
    s_depth_func = s_depth_mask = 0;
    s_alpha_func = s_alpha_ref = s_cull = 0;
    s_stencil_func = s_stencil_ref = s_stencil_mask = 0;
    s_stencil_write = s_stencil_pass_op = 0;
    for (int r = 0; r < 4; ++r) {
        s_region_writes[r] = 0;
        s_region_stencil[r] = r << 4;
    }
}

static void set_region_stencil(int under) {
    for (int r = 0; r < 4; ++r) {
        s_region_stencil[r] = (r << 4) | under;
        s_region_writes[r] = 0;
    }
}

static void fail(const char *what) {
    fprintf(stderr, "FAIL: %%s\n", what);
    exit(1);
}

#define CHECK(cond, what)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fail(what);                                                                            \
        }                                                                                          \
    } while (0)

void kj_gpu_use_program(int program) { s_program = program; }
int kj_gpu_uloc_2d_xform(void) { return 7; }
void kj_gpu_tev_vertex_color(void) { s_tev_called = true; }
void kj_g2d_blend_off(void) { s_blend_off = true; }
void C3D_FVUnifSet(int shader, int loc, float a, float b, float c, float d);
int kj_gpu_uloc_2d_uvscale(void) { return 8; }
static void set_view_xform(const kj_target *t, const kj_g2d_view *v) {
    (void)t;
    (void)v;
}
#define kj_g2d_set_span_xform prod_kj_g2d_set_span_xform
%s
#undef kj_g2d_set_span_xform
void kj_g2d_set_span_xform(const kj_g2d_span *c) {
    s_span_xform_called = true;
    prod_kj_g2d_set_span_xform(c);
}
kj_v2d *kj_gpu_quads_alloc(uint32_t quads, uint32_t *first) {
    ++s_alloc_calls;
    if (s_alloc_fail || quads != 1) {
        return NULL;
    }
    *first = 0;
    return s_quad;
}
void kj_gpu_draw_quads(uint32_t first, uint32_t count) {
    if (first != 0 || count != 1) {
        fail("quad draw range");
    }
    if (s_draw_calls >= 16) {
        fail("too many draws");
    }
    s_draw_ref[s_draw_calls] = s_stencil_ref;
    s_draw_func[s_draw_calls] = s_stencil_func;
    s_draw_mask[s_draw_calls] = s_stencil_mask;
    s_draw_write[s_draw_calls] = s_stencil_write;
    s_draw_op[s_draw_calls] = s_stencil_pass_op;
    ++s_draw_calls;
    for (int r = 0; r < 4; ++r) {
        bool match = s_stencil_func == GPU_ALWAYS;
        if (s_stencil_func == GPU_EQUAL) {
            match = (s_region_stencil[r] & s_stencil_mask) ==
                    (s_stencil_ref & s_stencil_mask);
        }
        if (!match) {
            continue;
        }
        ++s_region_writes[r];
        if (s_stencil_pass_op == GPU_STENCIL_REPLACE) {
            s_region_stencil[r] = (s_region_stencil[r] & ~s_stencil_write) |
                                  (s_stencil_ref & s_stencil_write);
        }
    }
}
void C3D_FVUnifSet(int shader, int loc, float a, float b, float c, float d) {
    if (shader != GPU_VERTEX_SHADER || (loc != 7 && loc != 8)) {
        fail("shader or uniform location");
    }
    if (loc != 7) {
        return;
    }
    s_xform[0] = a;
    s_xform[1] = b;
    s_xform[2] = c;
    s_xform[3] = d;
    s_xform_set = true;
}
void C3D_DepthTest(bool enable, int func, int mask) {
    CHECK(!enable, "rear plane depth test must be off");
    s_depth_func = func;
    s_depth_mask = mask;
}
void C3D_AlphaTest(bool enable, int func, int ref) {
    CHECK(!enable, "rear plane alpha test must be off");
    s_alpha_func = func;
    s_alpha_ref = ref;
}
void C3D_CullFace(int mode) { s_cull = mode; }
void C3D_StencilTest(bool enable, int func, int ref, int mask, int write) {
    CHECK(enable, "stencil test must be on");
    s_stencil_func = func;
    s_stencil_ref = ref;
    s_stencil_mask = mask;
    s_stencil_write = write;
}
void C3D_StencilOp(int sfail, int dfail, int pass) {
    if (sfail != GPU_STENCIL_KEEP || dfail != GPU_STENCIL_KEEP) {
        fail("stencil op");
    }
    s_stencil_pass_op = pass;
}

/* Exact production functions from g2d_effects.c. */
%s

static kj_target make_target(int width, int height, int sw, int sh) {
    kj_target t = {0};
    t.width = width;
    t.height = height;
    t.scale = 1.0f;
    t.offset_x = 0.0f;
    t.world.surface_w = sw;
    t.world.surface_h = sh;
    return t;
}

static void near(float a, float b) {
    if (a < b - 0.0001f || a > b + 0.0001f) {
        fail("xform");
    }
}

static void expect_full_quad(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    CHECK(s_draw_calls >= 1, "expected draw");
    CHECK(s_quad[0].x == 0 && s_quad[0].y == 0, "quad origin");
    CHECK(s_quad[1].x == w && s_quad[1].y == 0, "quad width");
    CHECK(s_quad[2].x == 0 && s_quad[2].y == h, "quad height");
    CHECK(s_quad[3].x == w && s_quad[3].y == h, "quad far corner");
    for (int i = 0; i < 4; ++i) {
        CHECK(s_quad[i].u == 0 && s_quad[i].v == 0, "quad uv");
        CHECK(s_quad[i].r == r && s_quad[i].g == g && s_quad[i].b == b &&
                  s_quad[i].a == a,
              "quad colour");
    }
}

static void expect_state(int program, bool span_xform) {
    CHECK(s_program == program, "program");
    CHECK(s_span_xform_called == span_xform, "span xform");
    CHECK(s_tev_called, "vertex colour TEV");
    CHECK(s_blend_off, "blend off");
    CHECK(s_cull == GPU_CULL_NONE, "cull off");
    CHECK(s_depth_func == GPU_ALWAYS && s_depth_mask == GPU_WRITE_COLOR, "depth off");
    CHECK(s_alpha_func == GPU_ALWAYS && s_alpha_ref == 0, "alpha test off");
}

static void test_legacy_surface(void) {
    reset();
    kj_g3_frame g3 = { .clear_color = 0x001Fu | (16u << 16), .batch_count = 3 };
    kj_frame_input in = { .g3 = &g3 };
    kj_target t = make_target(400, 240, 400, 240);
    kj_g2d_span c = { .in = &in, .target = &t, .capture = false };
    kj_g2d_fx f = { .windows = false, .active = 0x0Fu };
    for (int r = 0; r < 4; ++r) {
        f.region_enable[r] = 0x3Fu;
    }
    set_region_stencil(0);
    kj_g2d_3d_rear_plane(&c, &f, 2);
    CHECK(s_alloc_calls == 1 && s_draw_calls == 1, "legacy one draw");
    expect_full_quad(400, 240, 255, 0, 0, 132);
    expect_state(KJ_PROGRAM_2D, false);
    near(s_xform[0], -2.0f / 240.0f);
    near(s_xform[1], 1.0f);
    near(s_xform[2], -2.0f / 400.0f);
    near(s_xform[3], 1.0f);
    CHECK(s_draw_func[0] == GPU_ALWAYS && s_draw_mask[0] == 0 &&
              s_draw_write[0] == 0x03,
          "no-window stencil test");
    CHECK(s_draw_op[0] == GPU_STENCIL_REPLACE && s_draw_ref[0] == 2, "flags write");
    for (int r = 0; r < 4; ++r) {
        CHECK(s_region_writes[r] == 1, "legacy covers every pixel");
        CHECK((s_region_stencil[r] & 0x03) == 2, "flags written");
        CHECK((s_region_stencil[r] & 0x30) == (r << 4), "window bits preserved");
    }
}

static void test_transparent_and_empty(void) {
    reset();
    kj_g3_frame g3 = { .clear_color = 0x7FFFu, .batch_count = 0 };
    kj_frame_input in = { .g3 = &g3 };
    kj_target t = make_target(400, 240, 400, 240);
    kj_g2d_span c = { .in = &in, .target = &t };
    kj_g2d_fx f = { .windows = false, .active = 1 };
    for (int r = 0; r < 4; ++r) {
        f.region_enable[r] = 0x3Fu;
    }
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 0 && s_draw_calls == 0, "alpha 0 draws nothing");
    g3.clear_color = 0x7FFFu | (31u << 16);
    g3.batch_count = 0;
    set_region_stencil(0);
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 1 && s_draw_calls == 1, "empty frame draws rear plane");
    expect_full_quad(400, 240, 255, 255, 255, 255);
    g3.clear_color = 0u;
    reset();
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 0 && s_draw_calls == 0, "black transparent draws nothing");
    in.g3 = NULL;
    g3.clear_color = 0x7FFFu | (31u << 16);
    reset();
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 0 && s_draw_calls == 0, "no frame draws nothing");
}

static void test_world_surfaces(void) {
    const int sizes[3][2] = { {400, 240}, {320, 240}, {200, 120} };
    for (int i = 0; i < 3; ++i) {
        reset();
        kj_g3_frame g3 = { .clear_color = 0x03E0u | (31u << 16), .batch_count = 0 };
        kj_frame_input in = { .g3 = &g3 };
        kj_target t = make_target(400, 240, sizes[i][0], sizes[i][1]);
        kj_g2d_span c = { .in = &in, .target = &t };
        kj_g2d_fx f = { .windows = false, .active = 1 };
        for (int r = 0; r < 4; ++r) {
            f.region_enable[r] = 0x3Fu;
        }
        set_region_stencil(0);
        kj_g2d_3d_rear_plane(&c, &f, 0);
        CHECK(s_draw_calls == 1, "surface draw");
        expect_full_quad(sizes[i][0], sizes[i][1], 0, 255, 0, 255);
        near(s_xform[0], -2.0f / (float)sizes[i][1]);
        near(s_xform[1], 1.0f);
        near(s_xform[2], -2.0f / (float)sizes[i][0]);
        near(s_xform[3], 1.0f);
        expect_state(KJ_PROGRAM_2D, false);
    }
}

static void test_capture(void) {
    const int dims[2][2] = { {128, 128}, {256, 192} };
    for (int i = 0; i < 2; ++i) {
        reset();
        kj_g3_frame g3 = { .clear_color = 0x7FFFu | (31u << 16), .batch_count = 0 };
        kj_frame_input in = { .g3 = &g3 };
        kj_target t = make_target(dims[i][0], dims[i][1], 256, 192);
        kj_g2d_span c = { .in = &in, .target = &t, .capture = true };
        kj_g2d_fx f = { .windows = false, .active = 1 };
        for (int r = 0; r < 4; ++r) {
            f.region_enable[r] = 0x3Fu;
        }
        set_region_stencil(0);
        kj_g2d_3d_rear_plane(&c, &f, 0);
        CHECK(s_draw_calls == 1, "capture draw");
        expect_full_quad(dims[i][0], dims[i][1], 255, 255, 255, 255);
        expect_state(KJ_PROGRAM_2D_CAP, true);
        CHECK(s_xform_set, "capture sets its span xform");
        near(s_xform[0], 2.0f / (float)dims[i][0]);
        near(s_xform[1], -1.0f);
        near(s_xform[2], -2.0f / (float)dims[i][1]);
        near(s_xform[3], 1.0f);
    }
}

static void test_capture_field_view(void) {
    reset();
    kj_g3_frame g3 = { .clear_color = 0x7FFFu | (31u << 16), .batch_count = 0 };
    kj_frame_input in = { .g3 = &g3 };
    kj_target t = make_target(400, 240, 256, 192);
    t.scale = 0.8f;
    t.offset_x = -40.0f; /* the view begins 40 physical pixels left of DS x=0 */
    kj_g2d_span c = { .in = &in, .target = &t, .capture = true };
    kj_g2d_fx f = { .windows = false, .active = 1 };
    for (int r = 0; r < 4; ++r) {
        f.region_enable[r] = 0x3Fu;
    }
    set_region_stencil(0);
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_draw_calls == 1, "capture field view draw");
    /* DS x = 50 is the screen's left edge: -offset_x / scale = 50. */
    CHECK(s_quad[0].x == 50 && s_quad[0].y == 0, "field-view capture left edge");
    CHECK(s_quad[1].x == 400 && s_quad[1].y == 0, "field-view capture right edge");
    CHECK(s_quad[2].x == 50 && s_quad[2].y == 240, "field-view capture bottom left");
    CHECK(s_quad[3].x == 400 && s_quad[3].y == 240, "field-view capture bottom right");
    for (int i = 0; i < 4; ++i) {
        CHECK(s_quad[i].r == 255 && s_quad[i].g == 255 && s_quad[i].b == 255 &&
                  s_quad[i].a == 255,
              "field-view capture colour");
    }
    expect_state(KJ_PROGRAM_2D_CAP, true);
    CHECK(s_xform_set, "field-view capture sets its span xform");
    near(s_xform[0], 2.0f * 0.8f / 400.0f);
    near(s_xform[1], 2.0f * -40.0f / 400.0f - 1.0f);
    near(s_xform[2], -2.0f * 0.8f / 240.0f);
    near(s_xform[3], 1.0f);
}

static void test_windows(void) {
    kj_g3_frame g3 = { .clear_color = 0x7FFFu | (31u << 16), .batch_count = 0 };
    kj_frame_input in = { .g3 = &g3 };
    kj_target t = make_target(400, 240, 400, 240);
    kj_g2d_span c = { .in = &in, .target = &t };
    kj_g2d_fx f = { .windows = true, .active = 0x0Fu,
                    .region_enable = { 0x00, 0x01, 0x00, 0x01 } };
    reset();
    set_region_stencil(0);
    kj_g2d_3d_rear_plane(&c, &f, 1);
    CHECK(s_alloc_calls == 1 && s_draw_calls == 2, "two enabled window regions");
    CHECK(s_draw_func[0] == GPU_EQUAL && s_draw_ref[0] == ((1 << 4) | 1) &&
              s_draw_mask[0] == 0x30 && s_draw_write[0] == 0x03,
          "WIN0 region test");
    CHECK(s_draw_func[1] == GPU_EQUAL && s_draw_ref[1] == ((3 << 4) | 1) &&
              s_draw_mask[1] == 0x30 && s_draw_write[1] == 0x03,
          "OBJ window region test");
    CHECK(s_region_writes[0] == 0 && s_region_writes[1] == 1 &&
              s_region_writes[2] == 0 && s_region_writes[3] == 1,
          "only enabled regions painted");
    CHECK((s_region_stencil[0] & 0x03) == 0 && (s_region_stencil[1] & 0x03) == 1 &&
              (s_region_stencil[2] & 0x03) == 0 && (s_region_stencil[3] & 0x03) == 1,
          "flags set only where BG0 shows");
    reset();
    set_region_stencil(2);
    kj_g2d_3d_rear_plane(&c, &f, 1);
    CHECK((s_region_stencil[0] & 0x03) == 2 && (s_region_stencil[1] & 0x03) == 1 &&
              (s_region_stencil[3] & 0x03) == 1,
          "stencil replace semantics");
    reset();
    set_region_stencil(0);
    f.region_enable[0] = 0x00;
    f.region_enable[1] = 0x00;
    f.region_enable[2] = 0x01;
    f.region_enable[3] = 0x00;
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_draw_calls == 1 && s_draw_ref[0] == (2 << 4), "WIN1 region");
    for (int r = 0; r < 4; ++r) {
        f.region_enable[r] = 0x00;
    }
    reset();
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 0 && s_draw_calls == 0, "BG0 disabled everywhere");
    f.active = 0x01;
    f.region_enable[0] = 0x01;
    reset();
    set_region_stencil(0);
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_draw_calls == 1 && s_draw_ref[0] == 0, "inactive window ignored");
}

static void test_alloc_failure(void) {
    reset();
    s_alloc_fail = true;
    kj_g3_frame g3 = { .clear_color = 0x7FFFu | (31u << 16), .batch_count = 0 };
    kj_frame_input in = { .g3 = &g3 };
    kj_target t = make_target(400, 240, 400, 240);
    kj_g2d_span c = { .in = &in, .target = &t };
    kj_g2d_fx f = { .windows = false, .active = 1 };
    for (int r = 0; r < 4; ++r) {
        f.region_enable[r] = 0x3Fu;
    }
    kj_g2d_3d_rear_plane(&c, &f, 0);
    CHECK(s_alloc_calls == 1 && s_draw_calls == 0, "arena exhaustion is non-fatal");
}

int main(void) {
    test_legacy_surface();
    test_transparent_and_empty();
    test_world_surfaces();
    test_capture();
    test_capture_field_view();
    test_windows();
    test_alloc_failure();
    puts("PASS rear plane: RGB555/alpha, empty frames, world surfaces, capture, field view, windows");
    return 0;
}
"""


def source_checks():
    g2d = G2D.read_text(encoding="utf-8")
    effects = EFFECTS.read_text(encoding="utf-8")
    helper = function(effects, "void kj_g2d_3d_rear_plane(")
    if "C3D_RenderTargetClear" in helper or "kj_gpu_scissor" in helper:
        raise SystemExit("rear plane may not clear the target or override the scissor")
    if g2d.count("kj_g2d_3d_rear_plane(") != 1:
        raise SystemExit("expected exactly one rear-plane call site in g2d.c")
    span = function(g2d, "static void draw_span(")
    branch = span.index("if (bg == 0 && bg0_3d) {")
    stencil = span.index("const uint8_t stencil =", branch)
    call = span.index("kj_g2d_3d_rear_plane(", branch)
    g3d = span.index("kj_g3d_draw(", call)
    if not (branch < stencil < call < g3d):
        raise SystemExit("rear plane must draw at BG0's priority before 3D geometry")
    composite = function(effects, "void kj_g2d_composite_world_2x(")
    alpha = composite.index("C3D_AlphaTest(true, GPU_GREATER, 0)")
    blend = composite.index("kj_g2d_blend_off()")
    draw = composite.index("kj_gpu_draw_quads(first, 1)")
    if not (blend < alpha < draw):
        raise SystemExit("2x composite must discard transparent offscreen pixels")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("gcc") or "gcc")
    args = parser.parse_args()
    source_checks()
    effects = EFFECTS.read_text(encoding="utf-8")
    xform_parts = "\n\n".join(
        (
            function(effects, "void kj_g2d_set_xform_x("),
            function(effects, "void kj_g2d_set_xform("),
            function(effects, "void kj_g2d_set_span_xform("),
        )
    )
    parts = "\n\n".join(
        (
            function(effects, "static uint8_t rear_expand5("),
            function(effects, "static bool rear_region_visible("),
            function(effects, "void kj_g2d_3d_rear_plane("),
        )
    )
    harness = HARNESS % (xform_parts, parts)
    with tempfile.TemporaryDirectory(prefix="kj-rear-plane-") as tmp:
        tmp = Path(tmp)
        source = tmp / "rear_plane_test.c"
        exe = tmp / "rear_plane_test.exe"
        source.write_text(harness, encoding="utf-8")
        subprocess.run(
            [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
