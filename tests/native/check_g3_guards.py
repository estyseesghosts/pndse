#!/usr/bin/env python3
"""Build audit and host regressions for the P3 g3 correctness class.

Run from the repository root: python3 tests/native/check_g3_guards.py

The static audit fails the build if a new unguarded prim_rel rebase site
appears, or if any of the four P3 guards is removed. The host cases compile
the real kj_g3.c translation unit against small fixtures, sequentially, with
no parallel job flags.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")

RUNTIME = ROOT / "src/runtime"
G3_SOURCES = [
    "src/runtime/kj_g3_matrix.c",
    "src/runtime/kj_g3_arena.c",
    "src/runtime/kj_g3_dl_store.c",
    "src/runtime/kj_g3_dl_trust.c",
    "src/runtime/kj_g3_vertex_reuse.c",
    "tests/native/field_view_stubs.c",
]
INCLUDES = ["src", "src/runtime", "src/compat/nitro/include", "tests/native/stubs"]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def audit_rebase():
    """Every prim_rel subtraction must be guarded against the block base."""
    replay = read("src/runtime/kj_g3_replay_internal.h")
    lines = replay.splitlines()
    sites = [(i + 1, line) for i, line in enumerate(lines)
             if re.search(r"prim_rel\s*\[[^\]]+\]\s*-|\brel\s*-\s*last_block_rel", line)]
    if not sites:
        raise SystemExit("FAIL rebase: no prim_rel rebase site found; audit is stale")
    for lineno, line in sites:
        # The subtraction is guarded either on its own line or by the
        # immediately preceding two lines' conditional on the block base.
        window = "\n".join(lines[max(0, lineno - 3):lineno + 1])
        if "rel >= last_block_rel" not in window and "prim_valid" not in window:
            raise SystemExit(f"FAIL rebase: unguarded prim_rel subtraction at "
                             f"kj_g3_replay_internal.h:{lineno}: {line.strip()}")
    record = read("src/runtime/kj_g3_record_internal.h")
    g3 = read("src/runtime/kj_g3.c")
    if "rec_open_prim_rebasable" not in record or "rec_open_prim_rebasable(&e->exit)" not in g3:
        raise SystemExit("FAIL rebase: recording reject rec_open_prim_rebasable is missing")
    print(f"PASS rebase: {len(sites)} guarded prim_rel rebase site(s) and recording reject",
          flush=True)


def audit_cull_snap():
    replay = read("src/runtime/kj_g3_replay_internal.h")
    if not re.search(r"param_count\(op\)\s*!=\s*0\s*\?\s*words\[", replay):
        raise SystemExit("FAIL cull snap: dl_cull_snap_mask parameter load is unguarded")
    print("PASS cull snap: parameter load guarded by param_count(op) != 0", flush=True)


def audit_translate():
    stacks = read("src/runtime/kj_g3_stacks_internal.h")
    fn = stacks[stacks.index("static void translate_rows"):]
    fn = fn[:fn.index("\n}") + 2]
    if "uint64_t acc" not in fn or re.search(r"\bint64_t\s+acc\b", fn):
        raise SystemExit("FAIL translate_rows: unsigned accumulation is missing")
    print("PASS translate_rows: unsigned 64-bit accumulation", flush=True)


def audit_regen():
    replay = read("src/runtime/kj_g3_replay_internal.h")
    fn = replay[replay.index("static void dl_regen_block"):]
    fn = fn[:fn.index("\n}") + 2]
    if "if (!s_capture_scene)" not in fn:
        raise SystemExit("FAIL dl_regen_block: !s_capture_scene guard is missing")
    print("PASS dl_regen_block: !s_capture_scene guard", flush=True)


def run_case(log, name, fixture, extra_flags=(), trap_signed=False):
    exe = Path(log) / (name + ".exe")
    command = [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-DHGSS_PROFILE_OFF"]
    if trap_signed:
        # libgcc's overflow traps need no sanitizer runtime on this host.
        command += ["-ftrapv", "-g"]
    command += [f'-DSOURCE="{RUNTIME / "kj_g3.c"}"', "-I", str(ROOT)]
    for inc in INCLUDES:
        command += ["-I", str(ROOT / inc)]
    command += [str(ROOT / s) for s in G3_SOURCES]
    command += list(extra_flags)
    command += [str(ROOT / "tests/native" / fixture), "-o", str(exe)]
    subprocess.run(command, cwd=ROOT, check=True)
    subprocess.run([str(exe)], cwd=ROOT, check=True)
    print(f"PASS {name}", flush=True)


def main():
    global ROOT, RUNTIME
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=str(ROOT),
                        help="tree to audit (default: this checkout)")
    args = parser.parse_args()
    ROOT = Path(args.root).resolve()
    RUNTIME = ROOT / "src/runtime"
    audit_rebase()
    audit_cull_snap()
    audit_translate()
    audit_regen()
    scratch = os.path.expanduser("~/scratch")
    os.makedirs(scratch, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pndse-g3-guards-", dir=scratch) as log:
        run_case(log, "g3_rebase_test", "g3_rebase_test.c")
        run_case(log, "g3_cull_snap_test", "g3_cull_snap_test.c")
        run_case(log, "g3_translate_test", "g3_translate_test.c", trap_signed=True)
        run_case(log, "g3_discard_test", "g3_discard_test.c")
    print("== g3 guards: all cases passed", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
