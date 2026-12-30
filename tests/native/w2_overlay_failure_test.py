#!/usr/bin/env python3
"""W2 item 8: A3#12 record for the overlay allocation-failure seam (R06 P2).

Compiles the real NitroPort_SetOverlays/clear_overlays/OverlayCount/OverlayInfo
bodies against failing allocators. Run on the pre-P7 file (git 4a62e7d6^) it
reproduces abort(); run on the current tree it verifies graceful failure
propagation through NitroPort_Unimplemented and FALSE overlay queries.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PORT_OVERLAY = ROOT / "src/compat/nitro/src/port_overlay.c"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL overlay failure: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL overlay failure: unterminated {signature!r}")


HARNESS = r'''
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint8_t u8;
typedef int BOOL;
#define FALSE 0
#define TRUE 1
#define HW_ITCM 0u
#define HW_DTCM 0u
#define NITRO_PORT_OVERLAY_ITCM 0
#define NITRO_PORT_OVERLAY_DTCM 1
#define MI_PROCESSOR_ARM9 0

typedef struct {
    const char *name;
    u8 *dataStart, *dataEnd, *bssStart, *bssEnd;
    void *sinitStart, *sinitEnd;
    u32 region;
} NitroPortOverlay;
typedef struct {
    struct { u32 id; u8 *ram_address; u32 ram_size, bss_size, file_id;
             void *sinit_init, *sinit_init_end; } header;
    u32 target;
} FSOverlayInfo;
typedef u32 MIProcessor;
typedef u32 FSOverlayID;

static const NitroPortOverlay *sOverlays;
static u32 sCount;
static u8 **sInitialData;
static BOOL *sLoaded;
static uint32_t sSerial;

static int s_fail_calloc, s_fail_malloc, s_aborts, s_unimplemented, s_logs;
static jmp_buf s_return_to_test;

void test_abort(void) { ++s_aborts; longjmp(s_return_to_test, 1); }
void *test_calloc(size_t n, size_t size) {
    if (s_fail_calloc) return NULL;
    return calloc(n, size);
}
void *test_malloc(size_t size) {
    if (s_fail_malloc) return NULL;
    return malloc(size);
}
#define abort() test_abort()
#define calloc(n, s) test_calloc((n), (s))
#define malloc(s) test_malloc(s)

void NitroPort_Unimplemented(const char *what) { ++s_unimplemented; printf("reported: %s\n", what); }
void NitroPort_Log(const char *fmt, ...) { (void)fmt; ++s_logs; }
void NitroPort_MemoryWritten(const void *addr, unsigned bytes) { (void)addr; (void)bytes; }
#define NitroPort_OverlayInfo _real_overlay_info

__BODIES__

int main(void) {
    static u8 data[64], bss[64];
    static const NitroPortOverlay overlays[] = {
        { "ov0", data, data + sizeof(data), bss, bss + sizeof(bss), NULL, NULL, 2 }
    };
    FSOverlayInfo info;
    volatile int fail_calls;

    /* Table allocation failure: graceful return, no abort(). */
    for (fail_calls = 1; fail_calls <= 2; ++fail_calls) {
        s_fail_calloc = (fail_calls == 1);
        s_fail_malloc = (fail_calls == 2);
        s_aborts = s_unimplemented = 0;
        if (setjmp(s_return_to_test) == 0) {
            NitroPort_SetOverlays(overlays, 1);
        }
        if (s_aborts != 0) {
            fprintf(stderr, "FAIL overlay case %d: abort() called (R06 P2)\n", fail_calls);
            return 1;
        }
        if (s_unimplemented != 1 || NitroPort_OverlayCount() != 0 ||
            _real_overlay_info(&info, MI_PROCESSOR_ARM9, 0) != FALSE) {
            fprintf(stderr, "FAIL overlay case %d: failure not propagated\\n", fail_calls);
            return 1;
        }
    }
    puts("PASS overlay allocation failures: reported and propagated, no abort");
    return 0;
}
'''


def compile_and_run(text: str, cc: str, tmp: Path, name: str, expect_pass: bool) -> None:
    bodies = "\n\n".join([
        extract_function(text, "static void clear_overlays(") if "static void clear_overlays(" in text else "",
        extract_function(text, "void NitroPort_SetOverlays("),
        extract_function(text, "u32 NitroPort_OverlayCount("),
        extract_function(text, "static u32 LabelAddress("),
        extract_function(text, "BOOL NitroPort_OverlayInfo("),
    ])
    src = tmp / (name + ".c")
    exe = tmp / (name + ".exe")
    src.write_text(HARNESS.replace("__BODIES__", bodies), encoding="utf-8")
    subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", str(src), "-o", str(exe)],
                   check=True)
    res = subprocess.run([str(exe)], text=True, capture_output=True)
    if expect_pass and res.returncode != 0:
        raise SystemExit(f"FAIL overlay current: {res.stdout} {res.stderr}")
    if not expect_pass and res.returncode == 0:
        raise SystemExit("FAIL reproduction: pre-P7 did not abort")
    print((res.stdout + res.stderr).strip())


def main() -> int:
    cc = os.environ.get("CC", "gcc")
    current = PORT_OVERLAY.read_text(encoding="utf-8")
    if "abort(" in current:
        raise SystemExit("FAIL overlay failure: abort() still present in port_overlay.c")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-overlay-", dir=str(Path.home() / "scratch")) as tmp:
        pre = Path(tmp) / "pre_p7.c"
        subprocess.run(["git", "-C", str(ROOT), "show", "4a62e7d6^:src/compat/nitro/src/port_overlay.c"],
                       stdout=pre.open("w", encoding="utf-8"), check=True)
        pre_text = pre.read_text(encoding="utf-8")
        print("repro (pre-P7):")
        compile_and_run(pre_text, cc, Path(tmp), "pre", False)
        print("fix (current):")
        compile_and_run(current, cc, Path(tmp), "current", True)
    print("PASS R06 P2 overlay seam: same reproduction now passes")
    return 0


if __name__ == "__main__":
    sys.exit(main())