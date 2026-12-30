#!/usr/bin/env python3
"""W2 item 3: reproduce and verify the D3 APT-chainload soft reset path.

Compiles the real decision functions from src/app/main.c against stubbed libctru
APT calls. Verifies the success path (chainload to self, forwarder restore
argument preserved, full teardown), the failure path (logged exit-to-HOME
fallback), and that NitroPort_ResetSystem uses the relaunch seam.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "src/app/main.c"
FRAME = ROOT / "src/runtime/kj_frame.c"
BRIDGE = ROOT / "src/runtime/kj_bridge.h"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL soft reset: missing {signature!r}")
    brace = text.find("{", start)
    if brace < 0:
        raise SystemExit(f"FAIL soft reset: no body for {signature!r}")
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL soft reset: unterminated {signature!r}")


HARNESS = r'''
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
typedef int64_t s64;
typedef uint32_t u32;
typedef unsigned long ulong;
typedef int Result;
#define R_SUCCEEDED(r) ((r) >= 0)
#define R_FAILED(r) ((r) < 0)
static unsigned char s_shared_cfg[0x1000] __attribute__((aligned(8)));
#define OS_SHAREDCFG_VADDR ((uintptr_t)s_shared_cfg)

static const struct { const char *forwarder_prefix; } kj_port = {
    "kohjoh-forwarder:restore="
};
static volatile u32 s_apt_events = 0x7u;
static int s_argc;
static char **s_argv;

static Result s_apt_result = 0;
static int s_chainload_calls, s_terminate_calls, s_card_flush_calls;
static int s_audio_exit_calls, s_renderer_exit_calls, s_log_shutdown_calls;
static int s_romfs_exit_calls, s_gfx_exit_calls, s_exit_calls;
static char s_log[1024];
static jmp_buf s_return_to_test;

void kj_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_log + strlen(s_log), sizeof(s_log) - strlen(s_log), fmt, ap);
    va_end(ap);
}
Result APT_GetProgramID(u64 *out) {
    if (R_FAILED(s_apt_result)) {
        return s_apt_result;
    }
    *out = 0x0004000000ABCDEFULL;
    return 0;
}
void aptSetChainloaderToSelf(void) { ++s_chainload_calls; }
Result svcGetSystemInfo(s64 *out, u32 type, u32 param) {
    (void)type; (void)param;
    *out = 0x01000000;
    return 0;
}
void kj_audio_exit(void) { ++s_audio_exit_calls; }
void kj_renderer_exit(void) { ++s_renderer_exit_calls; }
void kj_log_shutdown(void) { ++s_log_shutdown_calls; }
void romfsExit(void) { ++s_romfs_exit_calls; }
void gfxExit(void) { ++s_gfx_exit_calls; }
static void test_exit(int code) {
    ++s_exit_calls;
    longjmp(s_return_to_test, code + 1);
}
#define exit(code) test_exit(code)

__BODIES__

static void reset_state(int apt_result, int argc, char **argv) {
    s_apt_result = apt_result;
    s_argc = argc;
    s_argv = argv;
    s_apt_events = 0x7u;
    s_chainload_calls = s_terminate_calls = s_card_flush_calls = 0;
    s_audio_exit_calls = s_renderer_exit_calls = s_log_shutdown_calls = 0;
    s_romfs_exit_calls = s_gfx_exit_calls = s_exit_calls = 0;
    s_log[0] = '\0';
    *(volatile u64 *)(OS_SHAREDCFG_VADDR + 0x808) = 0x1111222233334444ULL;
}

static int run_case(void) {
    if (setjmp(s_return_to_test) == 0) {
        kj_ctr_relaunch();
    }
    return s_exit_calls;
}

int main(void) {
    char *argv[] = { "sdmc:/3ds/kohjoh/kohjoh.3dsx",
                     "kohjoh-forwarder:restore=0004000000FEDCBA9" };

    /* Success: chainload to self, forwarder restore arg preserved. */
    reset_state(0, 2, argv);
    if (run_case() != 1) {
        fprintf(stderr, "FAIL success: exit not reached\n");
        return 1;
    }
    if (s_chainload_calls != 1 || s_apt_events != 0 ||
        *(volatile u64 *)(OS_SHAREDCFG_VADDR + 0x808) != 0x0004000000FEDCBA9ULL) {
        fprintf(stderr, "FAIL success: chainload=%d apt_events=%u shared=%016llx\n",
                s_chainload_calls, s_apt_events,
                (unsigned long long)*(volatile u64 *)(OS_SHAREDCFG_VADDR + 0x808));
        return 1;
    }
    if (s_audio_exit_calls != 1 || s_renderer_exit_calls != 1 ||
        s_log_shutdown_calls != 1 || s_romfs_exit_calls != 1 || s_gfx_exit_calls != 1) {
        fprintf(stderr, "FAIL success: incomplete teardown\n");
        return 1;
    }
    if (strstr(s_log, "exiting to HOME") != NULL) {
        fprintf(stderr, "FAIL success: logged HOME fallback\n");
        return 1;
    }
    puts("PASS chainload success: self relaunch, forwarder arg preserved, full teardown");

    /* Failure: APT unavailable -> logged exit-to-HOME fallback. */
    reset_state(-1, 2, argv);
    if (run_case() != 1) {
        fprintf(stderr, "FAIL fallback: exit not reached\n");
        return 1;
    }
    if (s_chainload_calls != 0 || strstr(s_log, "exiting to HOME") == NULL) {
        fprintf(stderr, "FAIL fallback: chainload=%d log=%s\n", s_chainload_calls, s_log);
        return 1;
    }
    if (s_audio_exit_calls != 1 || s_renderer_exit_calls != 1 || s_gfx_exit_calls != 1) {
        fprintf(stderr, "FAIL fallback: incomplete teardown\n");
        return 1;
    }
    puts("PASS chainload fallback: APT failure logs and exits to HOME");
    return 0;
}
'''


def main() -> int:
    main_text = MAIN.read_text(encoding="utf-8")
    frame_text = FRAME.read_text(encoding="utf-8")
    bridge_text = BRIDGE.read_text(encoding="utf-8")

    reset = extract_function(frame_text, "void NitroPort_ResetSystem(")
    if "kj_ctr_relaunch" not in reset or "kj_ctr_terminate" in reset:
        raise SystemExit("FAIL soft reset: NitroPort_ResetSystem still exits to HOME")
    if "kj_ctr_relaunch" not in bridge_text:
        raise SystemExit("FAIL soft reset: kj_ctr_relaunch missing from bridge")

    bodies = "\n\n".join([
        extract_function(main_text, "static void restore_forwarder_loader("),
        extract_function(main_text, "static void ctr_teardown("),
        extract_function(main_text, "static bool ctr_apt_chainload_self("),
        extract_function(main_text, "void kj_ctr_relaunch("),
    ])
    body = HARNESS.replace("__BODIES__", bodies)

    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-soft-reset-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(body, encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS D3 soft reset: APT chainload decision path and fallback")
    return 0


if __name__ == "__main__":
    sys.exit(main())