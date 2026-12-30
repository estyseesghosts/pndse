#!/usr/bin/env python3
"""W2 item 6: reproduce and verify the six backlog KJ_SCREEN_* IDs and names."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BRIDGE = ROOT / "src/runtime/kj_bridge.h"

LEGACY = [
    "unknown", "field", "battle", "title", "intro", "mainmenu", "oakspeech",
    "party", "summary", "bag", "pcbox", "pokedex", "pokegear", "gearmap",
    "gearphone", "gearradio", "gearconfig", "trainercard", "signature", "options",
    "flymap", "starter", "credits", "easychat", "naming", "other",
]
NEW = ["halloffame", "mysterygift", "pokewalker", "voltorbflip", "safari", "berrypots"]

HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include "runtime/kj_bridge.h"

static const char *const NAMES[KJ_SCREEN_COUNT] = KJ_SCREEN_NAMES_INIT;

int main(void) {
    static const char *const expected[] = { __EXPECTED__ };
    const unsigned want = (unsigned)(sizeof(expected) / sizeof(expected[0]));
    if (KJ_SCREEN_COUNT != want) {
        fprintf(stderr, "FAIL count: %u want %u\n", (unsigned)KJ_SCREEN_COUNT, want);
        return 1;
    }
    for (unsigned i = 0; i < want; ++i) {
        if (NAMES[i] == NULL || strcmp(NAMES[i], expected[i]) != 0) {
            fprintf(stderr, "FAIL name %u: %s want %s\n", i,
                    NAMES[i] != NULL ? NAMES[i] : "(null)", expected[i]);
            return 1;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (strcmp(NAMES[i], NAMES[j]) == 0) {
                fprintf(stderr, "FAIL duplicate name %s at %u and %u\n", NAMES[i], i, j);
                return 1;
            }
        }
    }
    /* override.c's screen_id() lookup drives wide_layouts.txt section names. */
    int found = -1;
    for (uint32_t i = 0; i < KJ_SCREEN_COUNT; ++i) {
        if (strcmp(NAMES[i], "voltorbflip") == 0) {
            found = (int)i;
        }
    }
    if (found != (int)KJ_SCREEN_VOLTORB_FLIP) {
        fprintf(stderr, "FAIL override lookup: voltorbflip = %d want %u\n",
                found, (unsigned)KJ_SCREEN_VOLTORB_FLIP);
        return 1;
    }
    printf("PASS screen IDs: %u unique names, backlog IDs 26..31 present\n", want);
    return 0;
}
'''


def main() -> int:
    bridge = BRIDGE.read_text(encoding="utf-8")
    if re.search(r"\b[0-9a-fA-F]{16}\b", bridge):
        raise SystemExit("FAIL screen IDs: no art hashes belong in kj_bridge.h")
    expected = ", ".join('"' + name + '"' for name in LEGACY + NEW)
    harness = HARNESS.replace("__EXPECTED__", expected)
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-screen-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(harness, encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "src"),
                        "-I", str(ROOT / "src/runtime"), str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS wideart screen IDs: engine IDs only, no art hashes")
    return 0


if __name__ == "__main__":
    sys.exit(main())