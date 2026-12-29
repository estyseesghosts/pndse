#!/usr/bin/env python3
"""Address/Undefined sanitizer variants for pure-C host modules.

The flags are added only here; production and normal host builds never use
them. Each case compiles a real first-party module with a small host fixture,
so a pass covers production code rather than a reimplementation in the harness.

Cases run in parallel. Exits 75 when the compiler has no sanitizer runtime,
because nothing was checked.

Run from the repository root: python tests/native/run_sanitizers.py
Set CC to select the compiler (default gcc).
"""

import functools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import case_pool
import run_host

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
SANITIZE = os.environ.get("KJ_SANITIZER_FLAGS",
                          "-fsanitize=address,undefined -fno-sanitize-recover=all "
                          "-fno-omit-frame-pointer -g -O1").split()
BASE = ["-std=gnu11", "-Wall", "-Wextra", *SANITIZE]

CASES = [
    ("san_config", ["tests/native/config_test.c", "src/app/config.c", "src/app/keyvalue.c"],
     ["src"]),
    ("san_cheats",
     ["tests/native/cheats_test.c", "tests/native/cheats_game.c",
      *run_host.CHEATS_SOURCES],
     ["src"], ["-lm", "-Wl,--wrap=fopen"]),
    ("san_cheats_menu",
     ["tests/native/cheats_menu_test.c", "tests/native/cheats_game.c",
      "src/cheats/menu.c", *run_host.CHEATS_SOURCES],
     ["src"], ["-lm"]),
    ("san_cheats_heap", ["tests/native/cheats_heap_test.c", "src/cheats/heap.c"], ["src"]),
    ("san_matrix", ["tests/native/kj_g3_matrix_test.c", "src/runtime/kj_g3_matrix.c"],
     ["src", "src/runtime"]),
    ("san_arena", ["tests/native/kj_g3_arena_test.c", "src/runtime/kj_g3_arena.c"],
     ["src", "src/runtime"]),
    ("san_arena_fault",
     ["tests/native/kj_g3_arena_fault_test.c", "src/runtime/kj_g3_arena.c"],
     ["src", "src/runtime"],
     ["-DKJ_G3_ARENA_MALLOC=kj_g3_arena_test_malloc",
      "-DKJ_G3_ARENA_FREE=kj_g3_arena_test_free"]),
    ("san_store",
     ["tests/native/kj_g3_dl_store_test.c", "src/runtime/kj_g3_dl_store.c"],
     ["src", "src/runtime"]),
    ("san_trust",
     ["tests/native/kj_g3_dl_trust_test.c", "src/runtime/kj_g3_dl_trust.c"],
     ["src", "src/runtime", "src/compat/nitro/include"]),
    ("san_cull", ["tests/native/kj_g3_cull_test.c"], ["src", "src/runtime"]),
    ("san_cadence",
     ["tests/native/picture_cadence_test.c", "src/runtime/kj_capture_rules.c"], ["src"]),
    ("san_gpu_commands",
     ["tests/native/gpu_commands_test.c", "src/graphics/pica/gpu_commands.c"],
     ["tests/native/stubs"]),
    ("san_gpu_uniforms",
     ["tests/native/gpu_uniforms_test.c", "src/graphics/pica/gpu_uniforms.c"],
     ["tests/native/stubs"]),
    ("san_side_quads",
     ["tests/native/side_quads_test.c", "src/graphics/g2d/g2d_sides.c"],
     ["tests/native/stubs", "src"], ["-DHGSS_PROFILE_OFF", "-lm"]),
    ("san_line_regs", ["tests/native/line_regs_test.c"],
     ["tests/native/stubs", "src/compat/nitro/include", "src/compat/nitro/src"]),
    ("san_world", ["tests/native/world_view_test.c", "src/graphics/world_view.c"],
     ["src"], ["-lm"]),
]


def available(tmp):
    """Probe for the sanitizer runtime; some Windows gcc builds omit it."""
    probe = tmp / "probe.c"
    probe.write_text("int main(void) { return 0; }\n", encoding="utf-8")
    result = subprocess.run([CC, *SANITIZE, str(probe), "-o", str(tmp / "probe.exe")],
                            capture_output=True, text=True)
    return result.returncode == 0


def sanitize(log, tmp, name, sources, includes, extra=()):
    """Builds one case with the sanitizers and runs it."""
    exe = tmp / (name + ".exe")
    args = [CC, *BASE, "-o", str(exe)]
    for include in includes:
        args += ["-I", str(ROOT / include)]
    args += [str(ROOT / source) for source in sources]
    args += extra
    case_pool.command(log, args, ROOT)
    case_pool.command(log, [exe], ROOT)
    log.append(f"PASS sanitizer: {name}")


def main():
    with tempfile.TemporaryDirectory(prefix="pndse-sanitize-") as tmp:
        tmp = Path(tmp)
        if not available(tmp):
            print(f"UNSUPPORTED: {CC} has no runtime for {SANITIZE}; "
                  "sanitizer variants not run on this host", flush=True)
            return 75
        # Case names are unique, so every case has its own executable.
        case_pool.run_cases(
            [(case[0], functools.partial(sanitize, tmp=tmp, name=case[0],
                                         sources=case[1], includes=case[2],
                                         extra=(case[3] if len(case) > 3
                                                else [])))
             for case in CASES], "sanitizer suite")
    print("== sanitizer suite: all cases passed", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
