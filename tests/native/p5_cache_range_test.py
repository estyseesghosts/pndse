#!/usr/bin/env python3
"""Host unit test for the NitroSDK cache-op ranges (P5).

Compiles the real port_cache_rounded(), DC_FlushRange() and
DC_InvalidateRange() bodies from src/compat/nitro/src/port_os.c against spy
functions for the 3DS cache-maintenance SVCs. Verifies 32-byte line rounding
(start down, end up), clean+invalidate vs invalidate-only dispatch, and empty
or overflowing ranges.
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
        raise SystemExit(f"FAIL cache range: missing {signature!r}")
    brace = text.find("{", start)
    if brace < 0:
        raise SystemExit(f"FAIL cache range: no body for {signature!r}")
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL cache range: unterminated {signature!r}")


HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t u32;

static u32 s_flush_begin, s_flush_size, s_flush_calls;
static u32 s_inv_begin, s_inv_size, s_inv_calls;

void port_test_cache_flush(u32 begin, u32 size) {
    s_flush_begin = begin;
    s_flush_size = size;
    ++s_flush_calls;
}

void port_test_cache_invalidate(u32 begin, u32 size) {
    s_inv_begin = begin;
    s_inv_size = size;
    ++s_inv_calls;
}

static void reset(void) {
    s_flush_begin = s_flush_size = s_flush_calls = 0;
    s_inv_begin = s_inv_size = s_inv_calls = 0;
}

#define PORT_CACHE_FLUSH(begin, size) port_test_cache_flush((begin), (size))
#define PORT_CACHE_INVALIDATE(begin, size) port_test_cache_invalidate((begin), (size))

__BODY__

int main(void) {
    static unsigned char buffer[4096] __attribute__((aligned(64)));

#ifdef KJ_CPU_ONLY_DS_DMA
    reset();
    DC_FlushRange(buffer + 17, 20);
    DC_InvalidateRange(buffer + 31, 1);
    if (s_flush_calls || s_inv_calls) return EXIT_FAILURE;
    puts("PASS CPU-only DS transfers issue no device cache operations");
    return EXIT_SUCCESS;
#endif

    /* Start down to the previous 32-byte line, end up to the next one. */
    reset();
    DC_FlushRange(buffer + 17, 20);
    if (s_flush_calls != 1 || s_flush_begin != (u32)(uintptr_t)buffer ||
        s_flush_size != 64u) {
        fprintf(stderr, "FAIL flush rounding: begin %u size %u calls %u\n", s_flush_begin,
                s_flush_size, s_flush_calls);
        return EXIT_FAILURE;
    }
    if (s_inv_calls != 0) {
        fprintf(stderr, "FAIL flush called invalidate\n");
        return EXIT_FAILURE;
    }

    /* Invalidate uses the same rounding, without cleaning. */
    reset();
    DC_InvalidateRange(buffer + 31, 1);
    if (s_inv_calls != 1 || s_inv_begin != (u32)(uintptr_t)buffer ||
        s_inv_size != 32u || s_flush_calls != 0) {
        fprintf(stderr, "FAIL invalidate rounding: begin %u size %u calls %u\n", s_inv_begin,
                s_inv_size, s_inv_calls);
        return EXIT_FAILURE;
    }

    /* Already line-aligned: no extra lines. */
    reset();
    DC_FlushRange(buffer + 32, 32);
    if (s_flush_calls != 1 || s_flush_begin != (u32)(uintptr_t)buffer + 32u ||
        s_flush_size != 32u) {
        fprintf(stderr, "FAIL aligned range: begin %u size %u\n", s_flush_begin, s_flush_size);
        return EXIT_FAILURE;
    }

    /* Zero length and NULL are no-ops; no cache line is affected. */
    reset();
    DC_FlushRange(buffer, 0);
    DC_InvalidateRange(NULL, 64);
    if (s_flush_calls != 0 || s_inv_calls != 0) {
        fprintf(stderr, "FAIL empty range issued a cache op\n");
        return EXIT_FAILURE;
    }

    /* An address whose rounded end would wrap 32 bits is rejected. */
    reset();
    DC_FlushRange((const void *)(uintptr_t)0xFFFFFFE0u, 32u);
    DC_InvalidateRange((void *)(uintptr_t)0xFFFFFFE1u, 32u);
    if (s_flush_calls != 0 || s_inv_calls != 0) {
        fprintf(stderr, "FAIL overflowing range issued a cache op\n");
        return EXIT_FAILURE;
    }

    puts("PASS cache ranges: 32-byte round-down/round-up, flush/invalidate dispatch and guards");
    return EXIT_SUCCESS;
}
'''


def main() -> int:
    text = PORT_OS.read_text(encoding="utf-8")
    if "PORT_CACHE_FLUSH" not in text or "PORT_CACHE_INVALIDATE" not in text:
        raise SystemExit("FAIL cache range: DC_* ops are still no-ops")
    body = "\n\n".join([
        extract_function(text, "static int port_cache_rounded("),
        extract_function(text, "void DC_InvalidateRange("),
        extract_function(text, "void DC_FlushRange("),
    ])
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p5-cache-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(HARNESS.replace("__BODY__", body), encoding="utf-8")
        # The rounded ranges must stay inside 32 bits: link non-PIE, or a
        # PIE-by-default compiler puts the buffer above 4 GiB and the guard
        # correctly rejects it.
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-fno-pie", "-no-pie",
                        str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
        subprocess.run([cc, "-std=gnu11", "-O2", "-fno-pie", "-no-pie", "-DKJ_CPU_ONLY_DS_DMA",
                        str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
