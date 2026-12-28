#!/usr/bin/env python3
"""Host test for the inert-by-default NitroPort staging API.

Compiles production kj_stage.c and kj_field_view.c against stage_api_test.c.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]

def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-stage-") as tmp:
        exe = Path(tmp) / "stage_api_test.exe"
        cmd = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
               "-I", (ROOT / "src").as_posix(),
               "-I", (ROOT / "src/runtime").as_posix(),
               "-I", (ROOT / "src/compat/nitro/include").as_posix(),
               str(ROOT / "tests/native/stage_api_test.c"),
               str(ROOT / "src/runtime/kj_stage.c"),
               str(ROOT / "src/runtime/kj_field_view.c"),
               "-o", str(exe)]
        if "--show-cmd" in sys.argv:
            print(" ".join(cmd))
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    main()
