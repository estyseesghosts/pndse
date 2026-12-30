#!/usr/bin/env python3
"""W2 item 9: reproduce and verify the missing prototypes and cheats.txt sample."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
INPUT_H = ROOT / "src/app/input.h"
INPUT_C = ROOT / "src/app/input.c"
CRASH_H = ROOT / "src/diagnostics/crash.h"
CRASH_C = ROOT / "src/diagnostics/crash.c"
MAIN_C = ROOT / "src/app/main.c"
CHEATS = ROOT / "cheats/cheats.txt"

HARNESS = r'''
#include "app/input.h"
#include "diagnostics/crash.h"

void kj_input_clear(void) {
}
void kj_crash_uninstall(void) {
}
int main(void) {
    kj_input_clear();
    kj_crash_uninstall();
    return 0;
}
'''


def check_prototype(header: Path, source: Path, name: str) -> None:
    decl = re.search(r"\bvoid\s+" + name + r"\s*\(\s*void\s*\)\s*;", header.read_text())
    defn = re.search(r"\bvoid\s+" + name + r"\s*\(\s*void\s*\)\s*\{", source.read_text())
    if decl is None:
        raise SystemExit(f"FAIL prototype: {header.name} does not declare {name}")
    if defn is None:
        raise SystemExit(f"FAIL prototype: {source.name} does not define {name}")


def main() -> int:
    check_prototype(INPUT_H, INPUT_C, "kj_input_clear")
    check_prototype(CRASH_H, CRASH_C, "kj_crash_uninstall")
    if re.search(r"\bvoid\s+kj_input_clear\s*\(\s*void\s*\)\s*;", MAIN_C.read_text()):
        raise SystemExit("FAIL prototype: main.c still redeclares kj_input_clear")

    lines = [line.strip() for line in CHEATS.read_text(encoding="utf-8").splitlines()
             if re.match(r"^save_backups\s*=", line.strip())]
    if len(lines) != 1 or not re.match(r"^save_backups\s*=\s*on(\s|#|$)", lines[0]):
        raise SystemExit(f"FAIL cheats.txt sample: {lines!r} (want save_backups = on)")

    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-stragglers-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(HARNESS, encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                        "-Wmissing-prototypes", "-Werror", "-I", str(ROOT / "src"),
                        str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS stragglers: header prototypes, no duplicate, save_backups sample on")
    return 0


if __name__ == "__main__":
    sys.exit(main())