#!/usr/bin/env python3
"""Host harness for P1 APT suspend/sleep/HOME lifecycle and pacing.

Compiles the real app/main.c, app/input.c, runtime/kj_frame.c and
compat/nitro/src/port_timer.c against libctru/NitroSDK doubles in ~/scratch
and drives a suspend-cycle scenario. With --baseline it runs the exact same
harness against @- (the parent commit) to reproduce the defects first.

    python3 tests/native/lifecycle_suspend_test.py
    python3 tests/native/lifecycle_suspend_test.py --baseline
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = Path.home() / "scratch"

STUB_3DS = r"""/* libctru stand-in for the lifecycle host harness. */
#ifndef LIFECYCLE_TEST_3DS_H
#define LIFECYCLE_TEST_3DS_H

#include <stdbool.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
/* Match the DS ABI's 4-byte u64 alignment used by nitro_port.h. */
typedef uint64_t u64 __attribute__((aligned(4)));
typedef int32_t s32;
typedef int64_t s64 __attribute__((aligned(4)));
typedef uint32_t Handle;
typedef int Result;
#define R_SUCCEEDED(r) ((r) >= 0)
#define R_FAILED(r) ((r) < 0)

#define KEY_A (1u << 0)
#define KEY_B (1u << 1)
#define KEY_SELECT (1u << 2)
#define KEY_START (1u << 3)
#define KEY_DRIGHT (1u << 4)
#define KEY_DLEFT (1u << 5)
#define KEY_DUP (1u << 6)
#define KEY_DDOWN (1u << 7)
#define KEY_R (1u << 8)
#define KEY_L (1u << 9)
#define KEY_X (1u << 10)
#define KEY_Y (1u << 11)
#define KEY_TOUCH (1u << 12)
#define KEY_CPAD_RIGHT (1u << 13)
#define KEY_CPAD_LEFT (1u << 14)
#define KEY_CPAD_UP (1u << 15)
#define KEY_CPAD_DOWN (1u << 16)

typedef void (*ThreadFunc)(void *);
typedef struct { int unused; } aptHookCookie;
typedef enum {
    APTHOOK_ONSUSPEND = 0,
    APTHOOK_ONRESTORE,
    APTHOOK_ONSLEEP,
    APTHOOK_ONWAKEUP,
    APTHOOK_ONEXIT,
    APTHOOK_COUNT
} APT_HookType;
typedef void (*APT_HookFn)(APT_HookType, void *);
typedef enum { GSPGPU_EVENT_VBlank0 = 2 } GSPGPU_Event;
typedef enum { RESET_ONESHOT = 0, RESET_STICKY } ResetType;
typedef struct { int unused; } LightEvent;
typedef struct { uint16_t px, py; } touchPosition;

#define OS_SHAREDCFG_VADDR 0x1FF80000u
#define GFX_BOTTOM 1
#define GSP_BGR8_OES 0

void aptHook(aptHookCookie *cookie, APT_HookFn fn, void *param);
bool aptMainLoop(void);
void aptSetHomeAllowed(bool allowed);
Result APT_CheckNew3DS(bool *is_new);
Result APT_GetProgramID(u64 *out);
void aptSetChainloaderToSelf(void);
void osSetSpeedupEnable(bool enable);
void hidScanInput(void);
u32 hidKeysHeld(void);
u32 hidKeysDown(void);
void hidTouchRead(touchPosition *pos);
void gfxInitDefault(void);
void gfxSet3D(bool enable);
void gfxExit(void);
void gfxFlushBuffers(void);
void gfxSwapBuffers(void);
void gfxSetScreenFormat(int screen, int fmt);
void gfxSetDoubleBuffering(int screen, bool dbl);
void consoleInit(int screen, void *ctx);
void romfsExit(void);
Result svcGetSystemInfo(s64 *out, int type, int param);
#define SYSCLOCK_ARM11 268111856u
void svcSleepThread(s64 ns);
u64 svcGetSystemTick(void);
void gspSetEventCallback(GSPGPU_Event id, ThreadFunc cb, void *data, bool oneShot);
void gspWaitForVBlank(void);
void LightEvent_Init(LightEvent *event, ResetType reset_type);
void LightEvent_Signal(LightEvent *event);
int LightEvent_WaitTimeout(LightEvent *event, s64 timeout_ns);

#endif
"""

STUB_CITRO3D = r"""/* citro3d stand-in for the lifecycle host harness. */
#ifndef LIFECYCLE_TEST_CITRO3D_H
#define LIFECYCLE_TEST_CITRO3D_H
#include <stdint.h>
uint32_t C3D_FrameCounter(int screen);
#endif
"""

STUB_NITRO = r"""/* NitroSDK stand-in for port_timer.c and kj_frame.c on the host. */
#ifndef LIFECYCLE_TEST_NITRO_H
#define LIFECYCLE_TEST_NITRO_H

#include <nitro/types.h>

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define HW_IOREG_SIZE 0x400
#define OS_IE_TIMER0 (1u << 3)
/* port_timer.c casts these addresses to u32, so the host harness maps a
 * low page at 0x04000000 (MAP_FIXED) before running main(). Two 16-bit
 * registers per timer, 4-byte stride, match the DS TMx layout. */
#define REG_TM0CNT_L_ADDR 0x04000000u
#define REG_TM0CNT_H_ADDR 0x04000002u
typedef volatile u16 REGType16v;
extern volatile u32 reg_OS_IE;
extern volatile u32 reg_OS_IF;
extern volatile u16 reg_GX_VCOUNT;

#endif
"""

STUB_BUILD_ID = r"""#ifndef LIFECYCLE_TEST_BUILD_ID_H
#define LIFECYCLE_TEST_BUILD_ID_H
#define HGSS_BUILD_ID "lifecycle-test"
#define HGSS_BUILD_SHA "00000000"
#define HGSS_BUILD_DIRTY 0
#endif
"""


def command(*args):
    print("+", " ".join(str(a) for a in args), flush=True)
    result = subprocess.run([str(a) for a in args], cwd=ROOT, text=True, capture_output=True)
    if result.stdout:
        print(result.stdout, end="", flush=True)
    if result.stderr:
        print(result.stderr, end="", flush=True)
    return result.returncode


def source_checks(files):
    """A3#6: fail when a second aptHook or an unbounded pacing wait appears."""
    main_src = re.sub(r"/\*.*?\*/", "", files["main"], flags=re.S)
    main_src = re.sub(r"//[^\n]*", "", main_src)
    failures = []
    if len(re.findall(r"\baptHook\s*\(", main_src)) != 1:
        failures.append("main.c must have exactly one aptHook registration")
    if re.search(r"\bgspWaitForVBlank\s*\(", main_src):
        failures.append("main.c still has an unbounded gspWaitForVBlank call")
    if "gspSetEventCallback(" in main_src:
        failures.append("Citro3D owns both VBlank callbacks")
    if "aptSetHomeAllowed(true)" not in main_src:
        failures.append("main.c does not call aptSetHomeAllowed(true) at boot")
    hook = re.search(r"static void apt_lifecycle_hook\([^)]*\)\s*\{(.*?)\n\}", main_src, re.S)
    if hook is None:
        failures.append("main.c has no apt_lifecycle_hook")
    else:
        body = hook.group(1)
        for forbidden in ("CardFlush", "kj_log_flush_now", "kj_audio_", "TimerClock", "LightEvent",
                          "NitroPort_", "gsp"):
            if forbidden in body:
                failures.append(f"aptHook body does work: {forbidden}")
    if re.search(r"APTHOOK_ONEXIT[\s\S]{0,160}?(CardFlush|kj_log_flush_now|fwrite|fsExit)",
                 main_src):
        failures.append("ONEXIT does SD I/O")
    return failures


def baseline_files(tmp):
    """Read the parent commit's sources through read-only jj file show."""
    paths = {
        "main": "src/app/main.c",
        "input": "src/app/input.c",
        "frame": "src/runtime/kj_frame.c",
        "timer": "src/compat/nitro/src/port_timer.c",
    }
    out = {}
    for key, rel in paths.items():
        result = subprocess.run(
            ["jj", "file", "show", "--no-pager", "--color=never", "-r", "@-", rel],
            cwd=ROOT, text=True, capture_output=True, check=True)
        out[key] = result.stdout
        path = tmp / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(result.stdout)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", action="store_true",
                        help="run the same harness against @- to reproduce the defects")
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    args = parser.parse_args()

    SCRATCH.mkdir(parents=True, exist_ok=True)
    failures = []
    with tempfile.TemporaryDirectory(prefix="pndse-lifecycle-", dir=SCRATCH) as tmp:
        tmp = Path(tmp)
        inc = tmp / "inc"
        inc.mkdir()
        (inc / "3ds.h").write_text(STUB_3DS)
        (inc / "citro3d.h").write_text(STUB_CITRO3D)
        (inc / "nitro.h").write_text(STUB_NITRO)
        (inc / "build_id.h").write_text(STUB_BUILD_ID)

        if args.baseline:
            sources = baseline_files(tmp)
            for rel, text in sources.items():
                path = tmp / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            main_c = tmp / "src/app/main.c"
            input_c = tmp / "src/app/input.c"
            frame_c = tmp / "src/runtime/kj_frame.c"
            timer_c = tmp / "src/compat/nitro/src/port_timer.c"
        else:
            sources = {
                "main": (ROOT / "src/app/main.c").read_text(),
                "input": (ROOT / "src/app/input.c").read_text(),
                "frame": (ROOT / "src/runtime/kj_frame.c").read_text(),
                "timer": (ROOT / "src/compat/nitro/src/port_timer.c").read_text(),
            }
            failures += source_checks(sources)
            main_c = ROOT / "src/app/main.c"
            input_c = ROOT / "src/app/input.c"
            frame_c = ROOT / "src/runtime/kj_frame.c"
            timer_c = ROOT / "src/compat/nitro/src/port_timer.c"

        exe = tmp / "lifecycle_suspend.exe"
        base = [args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                "-I", inc, "-I", ROOT / "src", "-I", ROOT / "src/runtime",
                "-I", ROOT / "tests/native/stubs",
                "-I", ROOT / "src/compat/nitro/include",
                "-I", ROOT / "src/compat/nitro/src"]
        # -Dmain=app_main lets the harness own main(); the p1_* renames in the
        # defining translation units let the harness note each seam call. Each
        # unit gets its own defines, so compile separately then link once.
        compile_units = [
            (ROOT / "tests/native/lifecycle_suspend_test.c", []),
            (main_c, ["-Dmain=app_main"]),
            (input_c, ["-Dkj_input_clear=p1_kj_input_clear"]),
            (frame_c, ["-Dkj_ds_force_publish=p1_kj_ds_force_publish"]),
            (timer_c, ["-DNitroPort_TimerClockRestore=p1_NitroPort_TimerClockRestore"]),
            (ROOT / "src/runtime/kj_capture_rules.c", []),
        ]
        objects = []
        rc = 0
        for index, (unit, defines) in enumerate(compile_units):
            obj = tmp / ("unit%d.o" % index)
            cmd = base + defines + ["-c", "-o", obj, unit]
            rc = command(*cmd)
            if rc != 0:
                break
            objects.append(obj)
        if rc == 0:
            rc = command(args.cc, "-o", exe, *objects)
        if rc != 0:
            print("lifecycle suspend: build FAILED", flush=True)
            return 1
        rc = command(exe)
        if rc != 0:
            failures.append(f"harness exit {rc}")
        if args.baseline:
            if rc == 0 and not failures:
                print("ERROR: baseline unexpectedly passed", flush=True)
                return 1
            print("baseline reproduction: FAILED as expected", flush=True)
            return 0
        if failures:
            for item in failures:
                print("FAIL", item, flush=True)
            return 1
        return 0


if __name__ == "__main__":
    sys.exit(main())
