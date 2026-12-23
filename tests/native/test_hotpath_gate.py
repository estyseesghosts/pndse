#!/usr/bin/env python3
"""Prove the differential CI gate fails for the right reasons.

Four deliberate failures are exercised against the real harness:
  * a nonexistent reference;
  * a reference with no src/runtime/kj_g3.c;
  * an intentionally wrong expected hash;
  * a controlled semantic mutation in a reference's private header.

The synthetic references are dangling git objects made with plumbing; no
branch, ref or working-tree file is changed. This is a gate test, not a
substitute for check_hotpaths.py itself. The five runs are independent and
run in parallel.
"""

import functools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import case_pool
from reference_tree import engine_prefix

ROOT = Path(__file__).resolve().parents[2]
HARNESS = ROOT / "tests/native/check_hotpaths.py"

GIT_ENV = dict(os.environ,
               GIT_AUTHOR_NAME="terezi",
               GIT_AUTHOR_EMAIL="jules@foxtails.me",
               GIT_COMMITTER_NAME="terezi",
               GIT_COMMITTER_EMAIL="jules@foxtails.me")


def git(*args, input_text=None, env=None):
    proc = subprocess.run(["git", *args], cwd=ROOT, input=input_text, text=True,
                          capture_output=True, env=env)
    if proc.returncode != 0:
        raise RuntimeError(f"git {args}: {proc.stderr.strip()}")
    return proc.stdout.strip()


def harness(*args_and_log, should_fail, label, message=""):
    *args, log = args_and_log
    env = dict(os.environ, CI="true")
    proc = subprocess.run([sys.executable, HARNESS.as_posix(), *args], cwd=ROOT,
                          text=True, capture_output=True, env=env)
    output = proc.stdout + proc.stderr
    if should_fail:
        if proc.returncode == 0:
            raise SystemExit(f"gate test failed: harness accepted {label}\n{output}")
        if message not in output:
            raise SystemExit(f"gate test failed: wrong error for {label}\n{output}")
        log.append(f"PASS gate: {label} rejected; {output.splitlines()[-1]}")
    else:
        if proc.returncode != 0:
            raise SystemExit(f"gate test failed: harness rejected {label}\n{output}")
        log.append(f"PASS gate: {label} accepted")


def empty_commit():
    tree = git("mktree", input_text="", env=GIT_ENV)
    return git("commit-tree", tree, "-m", "gate: no runtime", env=GIT_ENV)


def mutated_commit(tmp):
    index = tmp / "gate-index"
    env = dict(GIT_ENV, GIT_INDEX_FILE=index.as_posix())
    git("read-tree", "HEAD", env=env)
    path = f"{engine_prefix(ROOT, 'HEAD')}/runtime/kj_g3_matrix.h"
    header = git("show", f"HEAD:{path}")
    mutated = header.replace("#define KJ_G3_FX_ONE 4096", "#define KJ_G3_FX_ONE 2048", 1)
    if mutated == header:
        raise SystemExit("gate test failed: KJ_G3_FX_ONE marker not found")
    blob = git("hash-object", "-w", "--stdin", input_text=mutated, env=GIT_ENV)
    git("update-index", "--cacheinfo", f"100644,{blob},{path}", env=env)
    tree = git("write-tree", env=env)
    return git("commit-tree", tree, "-p", "HEAD", "-m", "gate: mutated matrix scale",
               env=GIT_ENV)


def case(*args, label, **kwargs):
    return (label,
            functools.partial(harness, *args, label=label, **kwargs))


def main():
    with tempfile.TemporaryDirectory(prefix="pndse-gate-") as tmp:
        # The synthetic commits are made before anything runs beside them.
        cases = [
            case("--reference", "does-not-exist", should_fail=True,
                 label="nonexistent reference", message="is not a commit"),
            case("--reference", empty_commit(), should_fail=True,
                 label="missing reference source",
                 message="no src/runtime/kj_g3.c"),
            case("--expect-hash", "sound", "0000000000000000", should_fail=True,
                 label="intentionally changed output hash",
                 message="expected hash"),
            case("--reference", mutated_commit(Path(tmp)), should_fail=True,
                 label="controlled source mutation", message="FAIL"),
            case(should_fail=False, label="the unmodified tree"),
        ]
        case_pool.run_cases(cases, "gate")


if __name__ == "__main__":
    main()
