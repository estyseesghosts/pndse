#!/usr/bin/env python3
"""Run the host-side native regression suite (cleanup task 11).

No game assets or proprietary material are needed: every test compiles a first-party module
against small stubs. Run from the repository root:

    python tests/native/run_host.py [--cc gcc] [--jobs N]

The geometry/sound differential harness (check_hotpaths.py) is included.
Independent cases run in parallel.
"""

import argparse
import functools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import case_pool


ROOT = Path(__file__).resolve().parents[2]
CC = os.environ.get("CC", "gcc")
CHEATS_SOURCES = tuple(
    [f"src/cheats/{name}.c" for name in (
        "ask", "ask_data", "ask_kept", "battle_info", "events", "facts", "heap",
        "keep", "lua_unit", "name_find", "names", "personality", "repel",
        "scripts", "settings", "state", "text")]
    + ["src/app/cheats.c", "src/app/keyvalue.c"])


def build_and_run(log, name, sources, includes, extra=(), link_extra=()):
    with tempfile.TemporaryDirectory(prefix="pndse-native-") as tmp:
        exe = Path(tmp) / (name + ".exe")
        args = [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-o", exe]
        for include in includes:
            include = Path(include)
            args += ["-I", include if include.is_absolute() else ROOT / include]
        args += [ROOT / source for source in sources]
        args += list(extra)
        args += list(link_extra)
        case_pool.command(log, args, ROOT)
        case_pool.command(log, [exe], ROOT)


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


def build_and_run_perf(log):
    with tempfile.TemporaryDirectory(prefix="pndse-perf-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(
            "#include <stdint.h>\n"
            "#define SYSCLOCK_ARM11 268111856u\n"
            "uint64_t svcGetSystemTick(void);\n")
        (tmp / "citro3d.h").write_text(
            "#include <stdint.h>\n"
            "uint32_t C3D_FrameCounter(int);\n")
        build_and_run(log, "perf_test", ["tests/native/perf_test.c"],
                      ["src", tmp])


def native_cases():
    """Returns one case per compiled host test."""
    cases = []

    def native(name, sources, includes, **kwargs):
        cases.append((name, functools.partial(
            build_and_run, name=name, sources=sources, includes=includes,
            **kwargs)))

    native("config_test", ["tests/native/config_test.c", "src/app/config.c",
                           "src/app/keyvalue.c"], ["src"])
    native("cheats_test",
           ["tests/native/cheats_test.c", "tests/native/cheats_game.c", *CHEATS_SOURCES],
           ["src"], link_extra=["-lm", "-Wl,--wrap=fopen"])
    native("screen_test", ["tests/native/screen_test.c", "src/runtime/kj_screen.c"],
           ["tests/native/stubs", "src", "src/runtime", "src/compat/nitro/include"])
    native("cheats_menu_test",
           ["tests/native/cheats_menu_test.c", "tests/native/cheats_game.c",
            "src/cheats/menu.c", *CHEATS_SOURCES],
           ["src"], link_extra=["-lm"])
    native("speed_test", ["tests/native/speed_test.c", "src/app/speed.c"], ["src"])
    native("cheats_heap_test",
           ["tests/native/cheats_heap_test.c", "src/cheats/heap.c"], ["src"])
    native("field_view_test",
           ["tests/native/field_view_test.c", "src/runtime/kj_field_view.c"],
           ["src", "src/runtime"])
    native("stage_test",
           ["tests/native/stage_test.c", "src/runtime/kj_stage.c",
            "src/runtime/kj_field_view.c"],
           ["src", "src/runtime", "src/compat/nitro/include"])
    native("kj_g3_matrix_test",
           ["tests/native/kj_g3_matrix_test.c", "src/runtime/kj_g3_matrix.c"],
           ["src", "src/runtime"])
    native("kj_g3_arena_test",
           ["tests/native/kj_g3_arena_test.c", "src/runtime/kj_g3_arena.c"],
           ["src", "src/runtime"])
    native("kj_g3_arena_fault_test",
           ["tests/native/kj_g3_arena_fault_test.c", "src/runtime/kj_g3_arena.c"],
           ["src", "src/runtime"],
           extra=["-DKJ_G3_ARENA_MALLOC=kj_g3_arena_test_malloc",
                  "-DKJ_G3_ARENA_FREE=kj_g3_arena_test_free"])
    native("kj_g3_dl_store_test",
           ["tests/native/kj_g3_dl_store_test.c", "src/runtime/kj_g3_dl_store.c"],
           ["src", "src/runtime"])
    native("kj_g3_dl_trust_test",
           ["tests/native/kj_g3_dl_trust_test.c", "src/runtime/kj_g3_dl_trust.c"],
           ["src", "src/runtime", "src/compat/nitro/include"])
    native("kj_g3_cull_test", ["tests/native/kj_g3_cull_test.c"],
           ["src", "src/runtime"])
    native("kj_bytes_test",
           ["tests/native/kj_bytes_test.c", "src/runtime/kj_bytes.c"], ["src"])
    native("capture_rules_test",
           ["tests/native/capture_rules_test.c", "src/runtime/kj_capture_rules.c"],
           ["src"])
    native("picture_cadence_test",
           ["tests/native/picture_cadence_test.c", "src/runtime/kj_capture_rules.c"],
           ["src"])
    native("fog_test",
           ["tests/native/fog_test.c", "src/graphics/g3d/fog.c"], ["src"])
    native("g3d_union_test", ["tests/native/g3d_union_test.c"], ["src", "src/runtime"])
    native("gpu_commands_test",
           ["tests/native/gpu_commands_test.c", "src/graphics/pica/gpu_commands.c"],
           ["tests/native/stubs"]),
    native("p5_gpu_bound_test",
           ["tests/native/p5_gpu_bound_test.c", "src/graphics/pica/gpu_commands.c"],
           ["tests/native/stubs"])
    native("gpu_uniforms_test",
           ["tests/native/gpu_uniforms_test.c", "src/graphics/pica/gpu_uniforms.c"],
           ["tests/native/stubs"])
    native("side_quads_test",
           ["tests/native/side_quads_test.c", "src/graphics/g2d/g2d_sides.c"],
           ["tests/native/stubs", "src"], extra=["-DHGSS_PROFILE_OFF"],
           link_extra=["-lm"])
    native("affine_bg_test",
           ["tests/native/affine_bg_test.c", "src/graphics/g2d/g2d_layers.c"],
           ["tests/native/stubs", "src"], extra=["-fno-builtin-lroundf"],
           link_extra=["-lm", "-Wl,--wrap=lroundf"])
    native("line_regs_test", ["tests/native/line_regs_test.c"],
           ["tests/native/stubs", "src/compat/nitro/include",
            "src/compat/nitro/src"])
    native("world_view_test",
           ["tests/native/world_view_test.c", "src/graphics/world_view.c"],
           ["src"], link_extra=["-lm"])
    cases.append(("perf_test", build_and_run_perf))
    return cases


def script_case(name, *args):
    def case(log):
        case_pool.command(
            log, [sys.executable, ROOT / "tests/native" / name, *args], ROOT)

    return (" ".join([name, *args]), case)


def main():
    global CC
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=CC)
    parser.add_argument("--jobs", type=int, default=None)
    args = parser.parse_args()
    CC = args.cc
    if args.jobs:
        os.environ["XTASK_JOBS"] = str(args.jobs)
    os.environ["CC"] = CC

    cases = native_cases()
    for script in ("test_textures.py", "test_hot_order.py", "test_wideart.py", "test_blend_order.py",
                   "test_rear_plane.py",
                   "test_wrapped_map.py", "test_g2d_retained.py", "test_transparent_tiles.py",
                   "test_atlas_recolor.py", "test_g3_diag.py",
                   "test_g3_lifecycle.py", "test_sound_gain.py", "test_renderer_diag.py",
                   "test_renderer_storage.py",
                   "test_save_backend.py", "test_save_import.py",
                   "pica_lighting_test.py",
                   "test_script_input.py", "test_hotpath_gate.py",
                   "test_audio_park.py", "lifecycle_suspend_test.py",
                   "p2_save_durability_test.py",
                   "check_g3_guards.py",
                   "p5_cache_range_test.py", "p5_crash_slots_test.py", "p5_gpu_bound_audit.py",
                   "p5_present_wait_test.py", "p5_swap_wait_timing_test.py",
                   "p5_stacksize_test.py",
                   "test_last_species.py", "test_affine_extent.py",
                   "check_cheats_bounds.py",
                   "p7_compat_honesty_test.py", "check_stub_honesty.py",
                   "test_stage_api.py", "test_affine_retained.py", "test_affine_atlas_cache.py",
                   "p8_perf_harness.py", "p8_vertex_group_test.py", "p8_timer_reciprocal_test.py", "p8_hblank_step_test.py", "p8_watch_stamps_test.py", "p8_perf_honesty_test.py", "p8_pmu_atomic_test.py",
                    "d4_menu_is_open_test.py", "d4_menu_tick_repro.py",
                    "w2_dev_gate_test.py", "w2_soft_reset_test.py",
                    "w2_loading_screen_test.py", "w2_dsp_notice_test.py",
                    "w2_screen_ids_test.py", "w2_cache_ops_test.py",
                    "w2_overlay_failure_test.py", "w2_stragglers_test.py",
                    "w2b_rtc_snapshot_test.py", "r3_terminate_hook_test.py"):
        cases.append(script_case(script))

    # The differentials are cases too; they run their own in parallel.
    cases.append(script_case("check_hotpaths.py"))
    summary = []
    if os.environ.get("KJ_CHECK_BRANCH_BASE"):
        reference = branch_reference()
        cases.append(script_case("check_hotpaths.py", "--reference", reference))
        summary.append(f"branch reference {reference}")
    case_pool.run_cases(cases, "host suite",
                        start_first=("test_hotpath_gate.py",
                                     "check_hotpaths.py",
                                     "pica_lighting_test.py"))
    summary.append(f"current {git('rev-parse', 'HEAD')}")
    summary.append(f"adjacent reference {git('rev-parse', '--verify', 'HEAD^')}")
    summary.append(f"compiler {CC}")
    summary.append("configurations: host gnu11 -O2; normal/profile differential modes")
    print("== host gate summary: " + "; ".join(summary), flush=True)


if __name__ == "__main__":
    main()
