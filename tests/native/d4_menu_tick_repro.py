#!/usr/bin/env python3
"""Standalone A3#12 reproduction for D4. Not wired into run_host.py (lead-owned)."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CHEATS = [f"src/cheats/{name}.c" for name in (
    "ask", "ask_data", "ask_kept", "battle_info", "events", "facts", "heap",
    "keep", "lua_unit", "name_find", "names", "personality", "repel",
    "scripts", "settings", "state", "text")]


def main():
    with tempfile.TemporaryDirectory(prefix="pndse-d4-") as tmp:
        exe = Path(tmp) / "d4_menu_tick_repro.exe"
        cmd = [sys.argv[1] if len(sys.argv) > 1 else "gcc",
               "-std=gnu11", "-O2", "-Wall", "-Wextra", "-o", str(exe),
               "-I", str(ROOT / "src"), "-I", str(ROOT / "tests/native/stubs"),
               str(ROOT / "tests/native/d4_menu_tick_repro.c"),
               str(ROOT / "tests/native/cheats_game.c"),
               str(ROOT / "src/cheats/menu.c")]
        cmd += [str(ROOT / s) for s in CHEATS]
        cmd += [str(ROOT / "src/app/cheats.c"), str(ROOT / "src/app/keyvalue.c"), "-lm"]
        subprocess.run(cmd, cwd=tmp, check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True)
    print("PASS d4 menu tick reproduction")


if __name__ == "__main__":
    main()
