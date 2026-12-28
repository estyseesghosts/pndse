#!/usr/bin/env python3
"""A3#6 class audit for GPU command-buffer pad-word bounds.

The defect class is a command writer whose capacity check counts only the
header and parameter words while also writing the odd-parity pad word. Any
first-party translation unit that writes gpuCmdBuf directly (or advances
gpuCmdBufOffset) must account for the pad in the same function's bound.
Run with --root to check another tree (used by the negative self-test).
"""

import argparse
from pathlib import Path
import re
import sys


WRITE_SITE = re.compile(r"\bgpuCmdBuf\s*\[|\bgpuCmdBufOffset\s*=[^=]")
PAD_BOUND = re.compile(r"\bwords_needed\b|\(\s*rest\s*&\s*1u?\s*\)|\bpad\b", re.IGNORECASE)


def c_files(root: Path):
    src = root / "src"
    for path in sorted(src.rglob("*.c")):
        if "third_party" in path.parts:
            continue
        yield path


def functions(text: str):
    """Yield (name, body) for top-level function definitions, by brace depth."""
    lines = text.splitlines()
    depth = 0
    start = None
    name = ""
    for i, line in enumerate(lines):
        if depth == 0 and "(" in line and "{" in line and not line.lstrip().startswith("//"):
            head = line.split("(", 1)[0].strip()
            if head and not head.startswith("#"):
                name = head.split()[-1]
                start = i
        depth += line.count("{") - line.count("}")
        if depth == 0 and start is not None:
            yield name, "\n".join(lines[start:i + 1])
            start = None
            name = ""


def check(root: Path) -> int:
    sites = 0
    failures = []
    for path in c_files(root):
        text = path.read_text(encoding="utf-8")
        for name, body in functions(text):
            if not WRITE_SITE.search(body):
                continue
            sites += 1
            if not PAD_BOUND.search(body):
                failures.append(f"{path.relative_to(root)}:{name}: direct gpuCmdBuf write without "
                                "an odd-parity pad-word bound")
    if sites == 0:
        failures.append("no gpuCmdBuf writer found; audit is not inspecting the wrapper")
    for failure in failures:
        print("FAIL " + failure)
    if failures:
        return 1
    print(f"PASS GPU pad-word bound audit: {sites} command-buffer writer(s) account for the pad")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    return check(args.root)


if __name__ == "__main__":
    sys.exit(main())
