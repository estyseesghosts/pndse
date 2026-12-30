#!/usr/bin/env python3
"""W2 item 7: reproduce and verify real ARM11 I-cache maintenance in port_os.c.

Compiles the real cache macros and cache-op bodies from
src/compat/nitro/src/port_os.c against spies for the 3DS cache SVCs. Checks the
full/ranged IMB decision path, 32-byte rounding, and the existing DC_* ranges.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PORT_OS = ROOT / "src/compat/nitro/src/port_os.c"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL cache ops: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL cache ops: unterminated {signature!r}")


def extract_macros(text: str) -> str:
    start = text.find("/* Cache maintenance for DC_FlushRange")
    end = text.find("extern unsigned char NitroPort_IoReg[];")
    if start < 0 or end < 0:
        raise SystemExit("FAIL cache ops: cache macro block missing")
    return text[start:end]


HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t u32;
typedef int BOOL;

static u32 s_flush_begin, s_flush_size, s_flush_calls;
static u32 s_inv_begin, s_inv_size, s_inv_calls;
static u32 s_store_proc, s_store_begin, s_store_size, s_store_calls;
static u32 s_ic_begin, s_ic_size, s_ic_calls, s_ic_all_calls;

void port_test_cache_flush(u32 begin, u32 size) {
    s_flush_begin = begin; s_flush_size = size; ++s_flush_calls;
}
void port_test_cache_invalidate(u32 begin, u32 size) {
    s_inv_begin = begin; s_inv_size = size; ++s_inv_calls;
}
u32 port_test_cache_store(u32 process, u32 addr, u32 size) {
    s_store_proc = process; s_store_begin = addr; s_store_size = size; ++s_store_calls;
    return 0;
}
void port_test_ic_invalidate_range(u32 begin, u32 size) {
    s_ic_begin = begin; s_ic_size = size; ++s_ic_calls;
}
void port_test_ic_invalidate_all(void) { ++s_ic_all_calls; }

static void reset(void) {
    s_flush_begin = s_flush_size = s_flush_calls = 0;
    s_inv_begin = s_inv_size = s_inv_calls = 0;
    s_store_proc = s_store_begin = s_store_size = s_store_calls = 0;
    s_ic_begin = s_ic_size = s_ic_calls = s_ic_all_calls = 0;
}

__MACROS__
__BODIES__

int main(void) {
    static unsigned char buffer[4096] __attribute__((aligned(64)));
    const u32 base = (u32)(uintptr_t)buffer;

    /* Full IMB: SVC 0x92 + 0x94. */
    reset();
    IC_InvalidateAll();
    if (s_ic_all_calls != 1 || s_ic_calls != 0 || s_store_calls != 0) {
        fprintf(stderr, "FAIL IC_InvalidateAll: full=%u range=%u store=%u\n",
                s_ic_all_calls, s_ic_calls, s_store_calls);
        return 1;
    }
    puts("PASS IC_InvalidateAll: full IMB");

    /* Range IMB: clean D-cache, then Luma SVC 0x93 on the rounded range. */
    reset();
    IC_InvalidateRange(buffer + 17, 20);
    if (s_store_calls != 1 || s_store_proc != 0xFFFF8001u ||
        s_store_begin != base || s_store_size != 64u ||
        s_ic_calls != 1 || s_ic_begin != base || s_ic_size != 64u ||
        s_ic_all_calls != 0 || s_flush_calls != 0 || s_inv_calls != 0) {
        fprintf(stderr, "FAIL IC_InvalidateRange: store(%u,%u,%u) ic(%u,%u) full=%u\n",
                s_store_proc, s_store_begin, s_store_size, s_ic_begin, s_ic_size, s_ic_all_calls);
        return 1;
    }
    puts("PASS IC_InvalidateRange: clean D-cache + rounded range IMB");

    /* Empty / NULL / overflowing ranges issue nothing. */
    reset();
    IC_InvalidateRange(NULL, 64);
    IC_InvalidateRange(buffer, 0);
    IC_InvalidateRange((void *)(uintptr_t)0xFFFFFFE0u, 32u);
    if (s_store_calls || s_ic_calls || s_ic_all_calls) {
        fprintf(stderr, "FAIL empty/overflow range issued an I-cache op\n");
        return 1;
    }

    /* Regression: P5 DC_* rounding and dispatch are unchanged. */
    reset();
    DC_FlushRange(buffer + 17, 20);
    if (s_flush_calls != 1 || s_flush_begin != base || s_flush_size != 64u || s_ic_calls != 0) {
        fprintf(stderr, "FAIL DC_FlushRange regression\n");
        return 1;
    }
    reset();
    DC_InvalidateRange(buffer + 31, 1);
    if (s_inv_calls != 1 || s_inv_begin != base || s_inv_size != 32u || s_ic_calls != 0) {
        fprintf(stderr, "FAIL DC_InvalidateRange regression\n");
        return 1;
    }
    puts("PASS DC_* regression: P5 rounding and dispatch unchanged");
    return 0;
}
'''


def main() -> int:
    text = PORT_OS.read_text(encoding="utf-8")
    for token in ("svc #0x92", "svc #0x93", "svc #0x94", "svcStoreProcessDataCache",
                  "0xFFFF8001u"):
        if token not in text:
            raise SystemExit(f"FAIL cache ops: __3DS__ path lacks {token!r}")

    bodies = "\n\n".join([
        extract_function(text, "static int port_cache_rounded("),
        extract_function(text, "void DC_InvalidateRange("),
        extract_function(text, "void DC_FlushRange("),
        extract_function(text, "void IC_InvalidateAll("),
        extract_function(text, "void IC_InvalidateRange("),
    ])
    harness = HARNESS.replace("__MACROS__", extract_macros(text)).replace("__BODIES__", bodies)
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-cache-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(harness, encoding="utf-8")
        # The rounded ranges must stay inside 32 bits: link non-PIE, or a
        # PIE-by-default compiler puts the buffer above 4 GiB and the guard
        # correctly rejects it.
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-fno-pie", "-no-pie",
                        "-DKJ_CACHE_OP_TEST", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS U1 cache-op seam: real ARM11 IMB wired, P5 DC ops preserved")
    return 0


if __name__ == "__main__":
    sys.exit(main())