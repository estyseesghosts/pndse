#!/usr/bin/env python3
"""Standalone A3#12 truth-table test for NitroPort_MenuIsOpen. Not wired into run_host.py (lead-owned)."""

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
        tmp = Path(tmp)
        common = [sys.argv[1] if len(sys.argv) > 1 else "gcc",
                  "-std=gnu11", "-O2", "-Wall", "-Wextra",
                  "-Werror=implicit-function-declaration",
                  "-I", str(ROOT / "src"), "-I", str(ROOT / "tests/native/stubs")]

        # The public header must compile as the only include of a unit, and
        # every exported definition in menu.c must have a prototype in it.
        header_unit = tmp / "header_only.c"
        header_unit.write_text('#include "compat/nitro/include/nitro_port_menu.h"\n')
        subprocess.run(common + ["-fsyntax-only", str(header_unit)], check=True)
        menu_obj = tmp / "menu.o"
        subprocess.run(common + ["-Wmissing-prototypes", "-Werror=missing-prototypes",
                                 "-c", "-o", str(menu_obj), str(ROOT / "src/cheats/menu.c")],
                       check=True)

        exe = tmp / "d4_menu_is_open_test.exe"
        cmd = common + ["-o", str(exe),
                        str(ROOT / "tests/native/d4_menu_is_open_test.c"),
                        str(ROOT / "tests/native/cheats_game.c"), str(menu_obj)]
        cmd += [str(ROOT / s) for s in CHEATS]
        cmd += [str(ROOT / "src/app/cheats.c"), str(ROOT / "src/app/keyvalue.c"), "-lm"]
        subprocess.run(cmd, cwd=tmp, check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True)
    print("PASS d4 menu is open")


if __name__ == "__main__":
    main()
