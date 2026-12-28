#!/usr/bin/env python3
"""Compile and run the host audio park/resume unit test, plus the NDSP
clear-before-free audit (A3#6)."""

from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
AUDIO = ROOT / "src/audio/audio.c"


def audit_clear_before_free(source: str) -> None:
    """Fails if any linearFree site lacks a preceding ndspChnWaveBufClear.

    Every site that frees the linear PCM allocation must first clear the NDSP
    channel's queued wave buffers (libctru ndsp/channel.h; coffeepot
    ctr/engineering/audio.md, Pitfalls). A new unguarded site fails this audit.
    """
    lines = source.splitlines()
    function_start = 0
    last_clear_line = 0
    free_lines = []
    for number, line in enumerate(lines, 1):
        if re.match(r"^[a-zA-Z_].*\([^;]*\)\s*\{", line):
            function_start = number
            last_clear_line = 0
        if "ndspChnWaveBufClear(" in line:
            last_clear_line = number
        if "linearFree(" in line and not line.lstrip().startswith("*"):
            free_lines.append((number, function_start, last_clear_line))
    for number, start, clear in free_lines:
        if clear < start:
            print(f"FAIL audio clear audit: linearFree at line {number} has no "
                  f"ndspChnWaveBufClear in its function", flush=True)
            raise SystemExit(1)
    print(f"PASS audio clear audit: {len(free_lines)} linearFree sites, "
          f"all after ndspChnWaveBufClear", flush=True)


def main() -> int:
    source = AUDIO.read_text()
    audit_clear_before_free(source)
    with tempfile.TemporaryDirectory(prefix="pndse-audio-") as directory:
        exe = Path(directory) / "audio_park_test"
        cmd = [
            CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-pthread", "-DHGSS_PROFILE_OFF",
            "-Wno-pointer-to-int-cast",
            "-I", str(ROOT / "tests/native/audio_stubs"),
            "-I", str(ROOT / "src"),
            str(AUDIO), str(ROOT / "tests/native/audio_park_test.c"),
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True, cwd=ROOT)
        subprocess.run([str(exe)], check=True, cwd=ROOT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
