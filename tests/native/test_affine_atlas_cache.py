#!/usr/bin/env python3
"""Host test for the affine tile-key atlas cache with extended palette banks.

Compiles production g2d_layers.c against affine_general_ref.c and a pal_id-
dependent atlas stub. Run from the repository root.
"""
import os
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
    parser = None
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("gcc") or "gcc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pndse-affine-atlas-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(THREEDS_H, encoding="utf-8")
        exe = tmp / "affine_atlas_cache_test.exe"
        subprocess.run(
            [args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-ffunction-sections", "-Wl,--gc-sections",
             "-include", str(tmp / "3ds.h"),
             f"-I{tmp}", f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests/native/stubs'}",
             str(ROOT / "tests/native/affine_atlas_cache_test.c"),
             str(ROOT / "tests/native/affine_general_ref.c"),
             str(ROOT / "src/graphics/g2d/g2d_layers.c"),
             "-lm", "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
