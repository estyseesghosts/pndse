#!/usr/bin/env python3
"""Host test for the affine extent and 8192-quad retained capacity.

Compiles the production g2d_layers.c, g2d_retained.c and kj_bytes.c with
affine_extent_test.c and affine_general_ref.c, using a small 3ds.h stand-in
for linearAlloc/linearFree. Run from the repository root:
python tests/native/test_affine_extent.py [--cc gcc]
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

THREEDS_H = """\
#ifndef STUB_3DS_H
#define STUB_3DS_H
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int32_t s32;
void *linearAlloc(size_t n);
void linearFree(void *p);
#endif
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("gcc") or "gcc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pndse-affine-extent-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(THREEDS_H, encoding="utf-8")
        exe = tmp / "affine_extent_test.exe"
        subprocess.run(
            [args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-ffunction-sections", "-Wl,--gc-sections",
             "-include", str(tmp / "3ds.h"),
             f"-I{tmp}", f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests/native/stubs'}",
             str(ROOT / "tests/native/affine_extent_test.c"),
             str(ROOT / "tests/native/affine_general_ref.c"),
             str(ROOT / "src/graphics/g2d/g2d_layers.c"),
             str(ROOT / "src/graphics/g2d/g2d_retained.c"),
             str(ROOT / "src/runtime/kj_bytes.c"),
             "-lm", "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
