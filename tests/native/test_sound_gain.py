#!/usr/bin/env python3
"""Checks the mixer's fused gain path against its exact arithmetic.

Both must leave identical voice and register state. The sound may differ only
by rounding: the exact path truncates after volume, after shift and after pan,
for each channel; the fused path rounds once, at the output.
"""

from __future__ import annotations

import array
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
# Each of 16 channels loses under 3 units to truncation (volume, shift, pan);
# the output stage halves the sum and truncates once more on either side.
MAX_DIFFERENCE = 16 * 3 // 2 + 2


def render(directory: Path, name: str, defines: list[str]) -> tuple[bytes, array.array]:
    """Builds one variant and returns its state log and its samples."""
    exe = directory / name
    pcm = directory / f"{name}.pcm"
    source = ROOT / "src/compat/nitro/src/port_sound_chip.c"
    subprocess.run(
        [CC, "-std=gnu99", "-O2", "-fwrapv", "-fno-strict-aliasing", "-fno-pie", "-no-pie",
         "-Wno-pointer-to-int-cast", "-Wno-int-to-pointer-cast", "-DHGSS_PROFILE_OFF",
         f'-DSOURCE="{source.as_posix()}"', "-I", str(ROOT / "src/compat/nitro/include"),
         *defines, str(ROOT / "tests/native/sound_gain_test.c"), "-o", str(exe)],
        check=True)
    state = subprocess.run([str(exe), str(pcm)], check=True, capture_output=True).stdout
    samples = array.array("h")
    samples.frombytes(pcm.read_bytes())
    return state, samples


def main() -> int:
    """Compares the variants and returns the process status."""
    with tempfile.TemporaryDirectory(prefix="pndse-gain-") as name:
        directory = Path(name)
        fused_state, fused = render(directory, "fused", [])
        exact_state, exact = render(directory, "exact", ["-DNITRO_SOUND_EXACT_MIX"])
    if fused_state != exact_state:
        print("FAIL sound gain: voice or register state differs")
        return 1
    if len(fused) != len(exact) or not any(exact):
        print("FAIL sound gain: nothing comparable was rendered")
        return 1
    differences = [a - b for a, b in zip(fused, exact)]
    worst = max(abs(d) for d in differences)
    rms = (sum(d * d for d in differences) / len(differences)) ** 0.5
    level = (sum(b * b for b in exact) / len(exact)) ** 0.5
    print(f"sound gain: {len(fused)} samples, worst difference {worst}, "
          f"rms {rms:.2f} against a signal rms of {level:.0f}")
    if worst > MAX_DIFFERENCE:
        print(f"FAIL sound gain: more than {MAX_DIFFERENCE}")
        return 1
    print("PASS sound gain: identical state, rounding differences only")
    return 0


if __name__ == "__main__":
    sys.exit(main())
