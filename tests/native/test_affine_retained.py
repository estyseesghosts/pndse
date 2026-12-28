"""Compile the real g2d sources with a counting atlas and test affine retention."""
import pathlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "src"
HOST = ROOT / "tests/native"

THREEDS_H = """\
#ifndef STUB_3DS_H
#define STUB_3DS_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int32_t s32;
static inline uint64_t svcGetSystemTick(void) { return 0; }
static inline void *linearAlloc(size_t n) { return malloc(n); }
static inline void linearFree(void *p) { free(p); }
#endif
"""

CITRO3D_H = """\
#ifndef STUB_CITRO3D_H
#define STUB_CITRO3D_H
#include <stdint.h>
#include <stdbool.h>
#include "3ds.h"
typedef struct C3D_Tex { void *data; int width, height; } C3D_Tex;
typedef struct C3D_RenderTarget C3D_RenderTarget;
typedef int GPU_TEXTURE_WRAP_PARAM;
enum { GPU_VERTEX_SHADER = 0, C3D_CLEAR_ALL = 1, GPU_NEAREST, GPU_REPEAT,
       GPU_CLAMP_TO_BORDER, GPU_ALWAYS, GPU_EQUAL, GPU_GREATER, GPU_GREATER_EQUAL,
       GPU_LESS, GPU_LEQUAL, GPU_KEEP, GPU_REPLACE, GPU_INVERT, GPU_WRITE_COLOR,
       GPU_CULL_NONE, GPU_STENCIL_KEEP = 0, GPU_STENCIL_REPLACE = 1,
       GPU_STENCIL_INVERT = 2, GPU_RGBA5551 = 0 };
static inline void C3D_FVUnifSet(int a, int b, float c, float d, float e, float f) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;
}
static inline void C3D_TexSetWrap(C3D_Tex *t, int a, int b) { (void)t;(void)a;(void)b; }
static inline void C3D_TexSetFilter(C3D_Tex *t, int a, int b) { (void)t;(void)a;(void)b; }
static inline bool C3D_TexInit(C3D_Tex *t, int w, int h, int f) { (void)t;(void)w;(void)h;(void)f; return true; }
static inline void C3D_TexDelete(C3D_Tex *t) { (void)t; }
static inline void C3D_DepthTest(bool a, int b, int c) { (void)a;(void)b;(void)c; }
static inline void C3D_AlphaTest(bool a, int b, int c) { (void)a;(void)b;(void)c; }
static inline void C3D_CullFace(int a) { (void)a; }
static inline void C3D_StencilTest(bool a, int b, int c, int d, int e) { (void)a;(void)b;(void)c;(void)d;(void)e; }
static inline void C3D_StencilOp(int a, int b, int c) { (void)a;(void)b;(void)c; }
static inline void C3D_RenderTargetClear(C3D_RenderTarget *r, int a, uint32_t b, uint32_t c) { (void)r;(void)a;(void)b;(void)c; }
static inline void C3D_FrameDrawOn(C3D_RenderTarget *r) { (void)r; }
#endif
"""


class AffineRetainedTest(unittest.TestCase):
    def test_affine_retained(self):
        with tempfile.TemporaryDirectory() as folder:
            out = pathlib.Path(folder)
            (out / "3ds.h").write_text(THREEDS_H)
            (out / "citro3d.h").write_text(CITRO3D_H)
            subprocess.run([
                "gcc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-ffunction-sections", "-Wl,--gc-sections",
                f"-I{out}", f"-I{SRC}", f"-I{SRC}/runtime",
                HOST / "affine_retained_test.c",
                HOST / "affine_general_ref.c",
                SRC / "graphics/g2d/g2d.c",
                SRC / "graphics/g2d/g2d_layers.c",
                SRC / "graphics/g2d/g2d_retained.c",
                "-lm", "-o", out / "test",
            ], check=True)
            run = subprocess.run([out / "test"], capture_output=True, text=True)
            if run.returncode != 0:
                self.fail(f"test binary failed ({run.returncode}):\n{run.stdout}{run.stderr}")
            print(run.stdout, end="")


if __name__ == "__main__":
    unittest.main()
