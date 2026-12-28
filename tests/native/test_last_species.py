#!/usr/bin/env python3
"""Host regression test for the KJ_LAST_SPECIES cap in settings.c.

Compiles the production settings.c and app/keyvalue.c twice: once with the
default Gen IV cap (493) and once with a Gen V build's override (649). The C
harness checks the script's 'species' upper bound, boundary acceptance and
rejection, and the menu step/digit clamps. Run from the repository root:
python tests/native/test_last_species.py [--cc gcc]
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r"""
#include "cheats/settings.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int high, int accepted, int rejected) {
    kj_setting out[KJ_SETTINGS_MAX];
    char script[128], value[KJ_SETTING_VALUE];

    snprintf(script, sizeof(script),
             "--@ first = %d; species; First\n", accepted);
    assert(kj_settings_read("test", script, strlen(script), "", 0u, out) == 1);
    assert(out[0].kind == KJ_SETTING_SPECIES);
    assert(out[0].low == 1 && out[0].step == 1 && out[0].high == high);
    assert(out[0].value == accepted);
    kj_setting_text(&out[0], value);
    assert(atoi(value) == accepted);

    snprintf(script, sizeof(script),
             "--@ first = %d; species; First\n", rejected);
    assert(kj_settings_read("test", script, strlen(script), "", 0u, out) == 0);

    /* Menu clamps respect the same cap. */
    assert(kj_settings_read("test", "--@ first = 1; species; First\n", 30u, "", 0u, out) == 1);
    assert(kj_setting_digits(&out[0]) == 3);
    out[0].value = high;
    kj_setting_step(&out[0], 1);
    assert(out[0].value == high);
    kj_setting_turn_digit(&out[0], 0, -1);
    assert(out[0].value == high - 1);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const int high = atoi(argv[1]);
    check(high, high, high + 1);
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("gcc") or "gcc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pndse-last-species-") as tmp:
        tmp = Path(tmp)
        source = tmp / "last_species_test.c"
        source.write_text(HARNESS, encoding="utf-8")
        for label, high, extra in (("default", 493, []),
                                   ("override", 649, ["-DKJ_LAST_SPECIES=649"])):
            exe = tmp / ("test_" + label + ".exe")
            subprocess.run(
                [args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                 f"-I{ROOT / 'src'}", str(source),
                 str(ROOT / "src/cheats/settings.c"), str(ROOT / "src/app/keyvalue.c"),
                 *extra, "-o", str(exe)],
                check=True,
            )
            subprocess.run([str(exe), str(high)], check=True)
    print("PASS KJ_LAST_SPECIES: default 493 and build override 649")


if __name__ == "__main__":
    main()
