#!/usr/bin/env python3
"""Compile the private headers touched by cleanup pass 3 independently.

A first-party header must be includable on its own in a valid translation
unit. The 3DS platform headers come first, as they do in every real TU; the
point of the check is that the private header brings its own direct
dependencies after that point.

Requires the devkitPro libctru headers (the four-variant build needs them
anyway). Run from the repository root: python tools/check_headers.py
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CTR = Path(os.environ.get("LIBCTRU_INCLUDE", "/opt/devkitpro/libctru/include"))
HEADERS = (
    "src/graphics/g2d/g2d.h",
    "src/graphics/g2d/g2d_internal.h",
    "src/graphics/renderer_diag_internal.h",
    "src/runtime/kj_g3.h",
    "src/runtime/kj_g3_dl_internal.h",
    "src/runtime/kj_g3_diag_internal.h",
)


def main():
    cc = os.environ.get("CC", "gcc")
    if not (CTR / "citro3d.h").is_file():
        sys.exit(f"libctru headers not found at {CTR}; set LIBCTRU_INCLUDE")
    with tempfile.TemporaryDirectory(prefix="pndse-headers-") as tmp:
        empty = Path(tmp) / "empty.c"
        empty.write_text("", encoding="utf-8")
        failed = False
        for header in HEADERS:
            result = subprocess.run(
                [cc, "-std=gnu11", "-fsyntax-only", "-include", "3ds.h",
                 "-include", "citro3d.h", "-include", header,
                 "-I", str(CTR), "-I", str(ROOT / "src"),
                 "-I", str(ROOT / "src/runtime"),
                 "-I", str(ROOT / "src/compat/nitro/include"),
                 empty.as_posix()], cwd=ROOT, capture_output=True, text=True)
            if result.returncode:
                failed = True
                print(f"FAIL {header}\n{result.stderr}")
            else:
                print(f"PASS {header}")
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
