#!/usr/bin/env python3
"""W2 item 1: reproduce and verify the script.txt/wide_layouts.txt dev gate.

Extracts the startup SD-load block from src/app/main.c and compiles it twice:
once with the shipping defaults (no KJ_DEV_BUILD) and once with KJ_DEV_BUILD.
Shipping builds must never load either SD file; dev builds keep both loads.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "src/app/main.c"
SCRIPT = ROOT / "src/app/script.c"


def extract_load_block(text: str) -> str:
    start = text.find("char script[128];")
    if start < 0:
        raise SystemExit("FAIL dev gate: startup script block missing")
    open_line = text.rfind("{", 0, start)
    depth = 0
    end = -1
    for i in range(open_line, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    if end < 0:
        raise SystemExit("FAIL dev gate: unterminated startup script block")
    line_start = text.rfind("\n", 0, open_line) + 1
    gate = text.rfind("#ifdef", 0, line_start)
    if gate >= 0 and text[gate:line_start].strip().startswith("#ifdef"):
        line_start = text.rfind("\n", 0, gate) + 1
    endif = text.find("#endif", end)
    if endif >= 0:
        end = text.find("\n", endif) + 1
    return text[line_start:end]

HARNESS = r'''
#include <stdio.h>
#include <string.h>

typedef struct { const char *root; } kj_paths;
static const kj_paths *paths;

static int s_script_calls, s_layout_calls;
static char s_script_path[128], s_layout_path[128];

void kj_script_load(const char *path) {
    ++s_script_calls;
    snprintf(s_script_path, sizeof(s_script_path), "%s", path);
}
void kj_layout_override_load(const char *path) {
    ++s_layout_calls;
    snprintf(s_layout_path, sizeof(s_layout_path), "%s", path);
}

int main(void) {
    static const kj_paths p = { "sdmc:/3ds/kohjoh" };
    paths = &p;
    __BLOCK_CALL__
    if (s_script_calls != __WANT_CALLS__ || s_layout_calls != __WANT_CALLS__) {
        fprintf(stderr, "FAIL loads: script=%d layout=%d want=%d\n",
                s_script_calls, s_layout_calls, __WANT_CALLS__);
        return 1;
    }
    if (__WANT_CALLS__ == 1 &&
        (strcmp(s_script_path, "sdmc:/3ds/kohjoh/script.txt") != 0 ||
         strcmp(s_layout_path, "sdmc:/3ds/kohjoh/wide_layouts.txt") != 0)) {
        fprintf(stderr, "FAIL paths: %s / %s\n", s_script_path, s_layout_path);
        return 1;
    }
    printf("PASS %s: script=%d layout=%d\n", __LABEL__, s_script_calls, s_layout_calls);
    return 0;
}
'''


def run_variant(cc: str, tmp: Path, block: str, dev: bool) -> None:
    src = tmp / ("dev.c" if dev else "ship.c")
    exe = tmp / ("dev.exe" if dev else "ship.exe")
    body = HARNESS.replace("__BLOCK_CALL__", block)
    body = body.replace("__WANT_CALLS__", "1" if dev else "0")
    body = body.replace("__LABEL__", '"KJ_DEV_BUILD"' if dev else '"shipping default"')
    cmd = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)]
    if dev:
        cmd.insert(1, "-DKJ_DEV_BUILD")
    src.write_text(body, encoding="utf-8")
    subprocess.run(cmd, check=True)
    subprocess.run([str(exe)], check=True)


def main() -> int:
    main_text = MAIN.read_text(encoding="utf-8")
    script_text = SCRIPT.read_text(encoding="utf-8")
    block = extract_load_block(main_text)

    if "debug:" not in script_text:
        raise SystemExit("FAIL dev gate: script.c lost the dev debug: parser")

    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-dev-gate-", dir=str(Path.home() / "scratch")) as tmp:
        run_variant(cc, Path(tmp), block, False)
        run_variant(cc, Path(tmp), block, True)
    print("PASS dev gate: shipping closed, dev keeps script.txt and wide_layouts.txt")
    return 0


if __name__ == "__main__":
    sys.exit(main())