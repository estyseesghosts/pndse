#!/usr/bin/env python3
"""Address/Undefined sanitizer variants for pure-C host modules.

The flags are added only here; production and normal host builds never use
them. Each case compiles a real first-party module with a small host fixture,
so a pass covers production code rather than a reimplementation in the harness.

Run from the repository root: python tests/native/run_sanitizers.py
Set CC to select the compiler (default gcc).
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
SANITIZE = os.environ.get("KJ_SANITIZER_FLAGS",
                          "-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1").split()
BASE = ["-std=gnu11", "-Wall", "-Wextra", *SANITIZE]

CASES = [
    ("san_config", ["tests/native/config_test.c", "src/app/config.c"], ["src"]),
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
    ("san_gpu_commands",
     ["tests/native/gpu_commands_test.c", "src/graphics/pica/gpu_commands.c"],
     ["tests/native/stubs"]),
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


def main():
    with tempfile.TemporaryDirectory(prefix="pndse-sanitize-") as tmp:
        tmp = Path(tmp)
        if not available(tmp):
            print(f"UNSUPPORTED: {CC} has no runtime for {SANITIZE}; "
                  "sanitizer variants not run on this host", flush=True)
            return 0
        for case in CASES:
            name, sources, includes = case[:3]
            extra = case[3] if len(case) > 3 else []
            exe = tmp / (name + ".exe")
            args = [CC, *BASE, "-o", str(exe)]
            for include in includes:
                args += ["-I", str(ROOT / include)]
            args += [str(ROOT / source) for source in sources]
            args += extra
            subprocess.run(args, cwd=ROOT, check=True)
            subprocess.run([str(exe)], cwd=ROOT, check=True)
            print(f"PASS sanitizer: {name}", flush=True)
    print("== sanitizer suite: all cases passed", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
