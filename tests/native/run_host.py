#!/usr/bin/env python3
"""Run the host-side native regression suite (cleanup task 11).

No game assets or proprietary material are needed: every test compiles a first-party module
against small stubs. Run from the repository root:

    python tests/native/run_host.py [--cc gcc]

The geometry/sound differential harness (check_hotpaths.py) is included.
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")


def run(args, **kwargs):
    print("+", " ".join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True, **kwargs)


def build_and_run(name, sources, includes, extra=(), link_extra=()):
    with tempfile.TemporaryDirectory(prefix="pndse-native-") as tmp:
        exe = Path(tmp) / (name + ".exe")
        args = [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-o", exe]
        for include in includes:
            include = Path(include)
            args += ["-I", include if include.is_absolute() else ROOT / include]
        args += [ROOT / source for source in sources]
        args += list(extra)
        args += list(link_extra)
        run(args)
        run([exe])


def git(*args, check=True):
    cmd = ["git", *[str(a) for a in args]]
    if check:
        return subprocess.check_output(cmd, cwd=ROOT, text=True).strip()
    return subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True).stdout.strip()


def branch_reference():
    """Resolve the true merge base with main for the full-branch differential.

    Never fall back to HEAD: a comparison of the tree with itself proves
    nothing. An explicit KJ_BRANCH_REFERENCE wins; otherwise derive the merge
    base from the PR base or origin/main.
    """
    explicit = os.environ.get("KJ_BRANCH_REFERENCE")
    if explicit:
        return subprocess.check_output(
            ["git", "rev-parse", "--verify", f"{explicit}^{{commit}}"],
            cwd=ROOT, text=True).strip()

    base = os.environ.get("GITHUB_BASE_SHA") or os.environ.get("BASE_SHA")
    if not base:
        if subprocess.run(["git", "rev-parse", "--verify", "origin/main^{commit}"],
                          cwd=ROOT, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL).returncode != 0:
            raise SystemExit(
                "error: no PR base and no origin/main; cannot resolve the branch base")
        base = "origin/main"
    try:
        sha = git("merge-base", base, "HEAD")
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f"error: cannot compute merge base of {base} and HEAD") from exc
    head = git("rev-parse", "HEAD")
    if sha == head:
        raise SystemExit(
            "error: branch base resolves to HEAD; refusing to compare the tree with itself")
    return sha


def build_and_run_perf():
    with tempfile.TemporaryDirectory(prefix="pndse-perf-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(
            "#include <stdint.h>\n"
            "#define SYSCLOCK_ARM11 268111856u\n"
            "uint64_t svcGetSystemTick(void);\n")
        (tmp / "citro3d.h").write_text(
            "#include <stdint.h>\n"
            "uint32_t C3D_FrameCounter(int);\n")
        build_and_run("perf_test", ["tests/native/perf_test.c"],
                      ["src", tmp])


def main():
    global CC
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=CC)
    args = parser.parse_args()
    CC = args.cc

    build_and_run("config_test", ["tests/native/config_test.c", "src/app/config.c"],
                  ["src"])
    build_and_run("field_view_test",
                  ["tests/native/field_view_test.c", "src/runtime/kj_field_view.c"],
                  ["src", "src/runtime"])
    build_and_run("kj_g3_matrix_test",
                  ["tests/native/kj_g3_matrix_test.c", "src/runtime/kj_g3_matrix.c"],
                  ["src", "src/runtime"])
    build_and_run("kj_g3_arena_test",
                  ["tests/native/kj_g3_arena_test.c", "src/runtime/kj_g3_arena.c"],
                  ["src", "src/runtime"])
    build_and_run("kj_g3_arena_fault_test",
                  ["tests/native/kj_g3_arena_fault_test.c", "src/runtime/kj_g3_arena.c"],
                  ["src", "src/runtime"],
                  extra=["-DKJ_G3_ARENA_MALLOC=kj_g3_arena_test_malloc",
                         "-DKJ_G3_ARENA_FREE=kj_g3_arena_test_free"])
    build_and_run("kj_g3_dl_store_test",
                  ["tests/native/kj_g3_dl_store_test.c", "src/runtime/kj_g3_dl_store.c"],
                  ["src", "src/runtime"])
    build_and_run("kj_g3_dl_trust_test",
                  ["tests/native/kj_g3_dl_trust_test.c", "src/runtime/kj_g3_dl_trust.c"],
                  ["src", "src/runtime", "src/compat/nitro/include"])
    build_and_run("kj_g3_cull_test", ["tests/native/kj_g3_cull_test.c"],
                  ["src", "src/runtime"])
    build_and_run("kj_bytes_test",
                  ["tests/native/kj_bytes_test.c", "src/runtime/kj_bytes.c"], ["src"])
    build_and_run("fog_test",
                  ["tests/native/fog_test.c", "src/graphics/g3d/fog.c"], ["src"])
    build_and_run("gpu_commands_test",
                  ["tests/native/gpu_commands_test.c", "src/graphics/pica/gpu_commands.c"],
                  ["tests/native/stubs"])
    build_and_run("line_regs_test", ["tests/native/line_regs_test.c"],
                  ["tests/native/stubs", "src/compat/nitro/include",
                   "src/compat/nitro/src"])
    build_and_run("world_view_test",
                  ["tests/native/world_view_test.c", "src/graphics/world_view.c"],
                  ["src"], link_extra=["-lm"])
    build_and_run_perf()

    for script in ("test_textures.py", "test_hot_order.py", "test_wideart.py", "test_blend_order.py",
                   "test_wrapped_map.py", "test_g2d_retained.py", "test_transparent_tiles.py",
                   "test_g3_diag.py",
                   "test_g3_lifecycle.py", "test_sound_gain.py", "test_renderer_diag.py",
                   "test_renderer_storage.py",
                   "test_save_backend.py", "test_save_import.py",
                   "pica_lighting_test.py",
                   "test_script_input.py", "test_hotpath_gate.py"):
        run([sys.executable, ROOT / "tests/native" / script])

    print("== differential: adjacent reference", flush=True)
    run([sys.executable, ROOT / "tests/native/check_hotpaths.py"])

    summary = []
    if os.environ.get("KJ_CHECK_BRANCH_BASE"):
        reference = branch_reference()
        print(f"== differential: full branch reference {reference}", flush=True)
        run([sys.executable, ROOT / "tests/native/check_hotpaths.py",
             "--reference", reference])
        summary.append(f"branch reference {reference}")
    summary.append(f"current {git('rev-parse', 'HEAD')}")
    summary.append(f"adjacent reference {git('rev-parse', '--verify', 'HEAD^')}")
    summary.append(f"compiler {CC}")
    summary.append("configurations: host gnu11 -O2; normal/profile differential modes")
    print("== host gate summary: " + "; ".join(summary), flush=True)


if __name__ == "__main__":
    main()
