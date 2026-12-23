#!/usr/bin/env python3
"""Targeted check for unbraced control bodies in first-party C.

clang-format does not add braces, and the Coffeepot style guide asks for them.
This is deliberately narrow: it only flags an if/for/while whose condition is
complete on one line and whose body starts on the next line. Single-line bodies
(`if (x) return;`) and vendored/decompiled sources are out of scope.

    python tools/check_unbraced.py
"""

import re
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
DIRS = ("src/app", "src/graphics", "src/audio", "src/storage",
        "src/diagnostics", "src/runtime", "tests/native")
HEAD = re.compile(r"^\s*(if|for|while)\s*\(.*\)\s*$")
IGNORED = ("{", "#", "//", "/*", "*")


def violations():
    found = []
    for directory in DIRS:
        base = ROOT / directory
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*.c")):
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
            for i, line in enumerate(lines[:-1]):
                if not HEAD.match(line):
                    continue
                nxt = lines[i + 1].strip()
                if nxt and not nxt.startswith(IGNORED):
                    found.append(f"{path.relative_to(ROOT)}:{i + 1}: {line.strip()} -> {nxt}")
    return found


def main():
    found = violations()
    for item in found:
        print(item)
    if found:
        print(f"unbraced control bodies: {len(found)}", file=sys.stderr)
        return 1
    print("unbraced control bodies: none")
    return 0


if __name__ == "__main__":
    sys.exit(main())
