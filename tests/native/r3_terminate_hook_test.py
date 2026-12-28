#!/usr/bin/env python3
"""A3#12 host reproduction for routed #3: the NitroPort_Terminate seam hook.

Compiles the real src/runtime/kj_frame.c against small doubles for the 3DS
app boundary and drives NitroPort_Terminate() with no port handler and with a
port handler. With --baseline it runs the exact same harness against @- to
reproduce the missing seam first:

    python3 tests/native/r3_terminate_hook_test.py --baseline
    python3 tests/native/r3_terminate_hook_test.py
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = Path.home() / "scratch"

HARNESS = r"""
#include "runtime/kj_port.h"

#include <nitro.h>
#include <nitro_port.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int s_hook_calls;
static bool s_hook_returns;
static jmp_buf s_done;

static void note(const char *event) {
    printf("STEP %s\n", event);
    fflush(stdout);
}

void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
    note("log");
}

void NitroPort_CardFlush(void) {
    note("card_flush");
}

void kj_ctr_terminate(void) {
    note("ctr_terminate");
    printf("HOOK_CALLS %d\n", s_hook_calls);
    fflush(stdout);
    exit(0);
}

#ifdef R3_HAS_HOOK
static void port_on_terminate(void) {
    ++s_hook_calls;
    note("hook");
    if (!s_hook_returns) {
        /* A port that shows an in-game error stays in its own loop. The
         * longjmp stands in for that loop in the host harness. */
        longjmp(s_done, 1);
    }
}
#endif

const kj_port_desc kj_port = {
    .name = "r3-terminate-test",
#ifdef R3_HAS_HOOK
    .on_terminate = port_on_terminate,
#endif
};

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s stay|return\n", argv[0]);
        return 2;
    }
    s_hook_returns = (argv[1][0] == 'r');
    if (setjmp(s_done) == 0) {
        NitroPort_Terminate();
    }
    printf("HOOK_CALLS %d\n", s_hook_calls);
    return 0;
}
"""


def command(*args, quiet=False):
    result = subprocess.run([str(a) for a in args], cwd=ROOT, text=True, capture_output=True)
    if result.returncode != 0 and not quiet:
        print("FAIL command:", " ".join(str(a) for a in args), flush=True)
        print(result.stdout, end="", flush=True)
        print(result.stderr, end="", flush=True)
    return result


def sources(tmp: Path, baseline: bool):
    """Place kj_port.h and kj_frame.c from @- or the working tree."""
    include_dir = tmp / "inc" / "runtime"
    include_dir.mkdir(parents=True, exist_ok=True)
    (include_dir.parent / "nitro.h").write_text(
        "#include <stdint.h>\n"
        "typedef uint8_t u8;\n"
        "typedef uint16_t u16;\n"
        "typedef uint32_t u32;\n"
        "typedef uint64_t u64 __attribute__((aligned(4)));\n"
        "typedef int32_t s32;\n"
        "typedef int BOOL;\n"
        "#define TRUE 1\n"
        "#define FALSE 0\n"
        "#define HW_IOREG_SIZE 0x400\n",
        encoding="utf-8")
    header = include_dir / "kj_port.h"
    frame = tmp / "kj_frame.c"
    if baseline:
        for rel, dest in (("src/runtime/kj_port.h", header), ("src/runtime/kj_frame.c", frame)):
            res = command("jj", "file", "show", "--no-pager", "--color=never", "-r", "@-", rel)
            if res.returncode != 0:
                raise SystemExit(f"FAIL baseline: cannot read {rel} from @-")
            dest.write_text(res.stdout, encoding="utf-8")
    else:
        header.write_text((ROOT / "src/runtime/kj_port.h").read_text(encoding="utf-8"),
                          encoding="utf-8")
        frame.write_text((ROOT / "src/runtime/kj_frame.c").read_text(encoding="utf-8"),
                         encoding="utf-8")


def build_case(tmp: Path, name: str, has_hook: bool, quiet: bool = False):
    cc = os.environ.get("CC", "gcc")
    harness = tmp / ("harness_" + name + ".c")
    harness.write_text(HARNESS, encoding="utf-8")
    exe = tmp / ("case_" + name)
    args = [
        cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
        "-ffunction-sections", "-Wl,--gc-sections",
        "-I", tmp / "inc",
        "-I", ROOT / "src",
        "-I", ROOT / "src/runtime",
        "-I", ROOT / "tests/native/stubs",
        "-I", ROOT / "src/compat/nitro/include",
    ]
    if has_hook:
        args.append("-DR3_HAS_HOOK")
    args += [str(harness), str(tmp / "kj_frame.c"), "-o", str(exe)]
    return command(*args, quiet=quiet), exe


def run_case(exe: Path, mode: str):
    return command(exe, mode)


def summarize(result):
    steps = []
    hook_calls = None
    for line in result.stdout.splitlines():
        parts = line.split()
        if parts and parts[0] == "STEP":
            steps.append(parts[1])
        elif parts and parts[0] == "HOOK_CALLS":
            hook_calls = int(parts[1])
    return steps, hook_calls


def check_case(label: str, result, want_steps, want_calls):
    if result.returncode != 0:
        print(f"FAIL {label}: exit {result.returncode}", flush=True)
        return False
    steps, hook_calls = summarize(result)
    if steps != want_steps or hook_calls != want_calls:
        print(f"FAIL {label}: steps={steps} hook_calls={hook_calls}, "
              f"want steps={want_steps} hook_calls={want_calls}", flush=True)
        return False
    print(f"PASS {label}: steps={steps} hook_calls={hook_calls}", flush=True)
    return True


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", action="store_true",
                        help="run the same harness against @- to reproduce the missing seam")
    args = parser.parse_args()
    SCRATCH.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="pndse-r3-terminate-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        sources(tmp, args.baseline)

        none_res, none_exe = build_case(tmp, "none", False, quiet=args.baseline)
        hook_res, hook_exe = build_case(tmp, "hook", True, quiet=args.baseline)

        expected_exit = ["log", "card_flush", "ctr_terminate"]
        ok = True

        if args.baseline:
            if none_res.returncode != 0:
                print("FAIL baseline/no handler: build failed", flush=True)
                ok = False
            elif not check_case("baseline/no handler", run_case(none_exe, "stay"),
                                expected_exit, 0):
                ok = False
            if hook_res.returncode == 0:
                print("FAIL baseline/handler: @- unexpectedly accepts the on_terminate hook",
                      flush=True)
                ok = False
            else:
                print("PASS baseline/handler: @- rejects .on_terminate (seam absent)", flush=True)
            print("baseline reproduction: FAILED as expected" if ok
                  else "ERROR: baseline reproduction incomplete", flush=True)
            return 0 if ok else 1

        if none_res.returncode != 0:
            print("FAIL no handler: build failed", flush=True)
            return 1
        ok = check_case("no handler", run_case(none_exe, "stay"), expected_exit, 0) and ok
        if hook_res.returncode != 0:
            print("FAIL handler: build failed", flush=True)
            return 1
        ok = check_case("handler stays", run_case(hook_exe, "stay"),
                        ["log", "card_flush", "hook"], 1) and ok
        ok = check_case("handler returns", run_case(hook_exe, "return"),
                        ["log", "card_flush", "hook", "ctr_terminate"], 1) and ok
        return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
