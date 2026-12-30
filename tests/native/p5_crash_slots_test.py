#!/usr/bin/env python3
"""Host unit test for crash-handler slot recycling in src/diagnostics/crash.c.

Compiles the real crash.c against libctru-shaped stubs and simulates threads
by changing the TLS handle returned by getThreadLocalStorage(), which is how
crash.c identifies the installing/faulting thread.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]

THREEDS_H = r'''
#ifndef TEST_3DS_H
#define TEST_3DS_H
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint8_t u8;
typedef uintptr_t uintptr;
typedef enum {
    ERRF_EXCEPTION_PREFETCH_ABORT,
    ERRF_EXCEPTION_DATA_ABORT,
    ERRF_EXCEPTION_UNDEFINED,
    ERRF_EXCEPTION_VFP
} ERRF_ExceptionType;
typedef struct { ERRF_ExceptionType type; u32 far, fsr; } ERRF_ExceptionInfo;
typedef struct {
    u32 r[13];
    u32 pc, lr, sp, cpsr;
} CpuRegisters;
typedef struct { u32 dummy; } ERRF_ExceptionData;

void *getThreadLocalStorage(void);
void threadOnException(void (*handler)(ERRF_ExceptionInfo *, CpuRegisters *),
                       void *stackTop, ERRF_ExceptionData *data);
void ERRF_ExceptionHandler(ERRF_ExceptionInfo *info, CpuRegisters *regs);
#endif
'''

HARNESS = r'''
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *s_current_tls;
void *getThreadLocalStorage(void) { return s_current_tls; }

#define MAX_INSTALLS 128
static void *s_install_stacks[MAX_INSTALLS];
static ERRF_ExceptionData *s_install_data[MAX_INSTALLS];
static unsigned s_installs;

void threadOnException(void (*handler)(ERRF_ExceptionInfo *, CpuRegisters *),
                       void *stackTop, ERRF_ExceptionData *data) {
    (void)handler;
    if (s_installs < MAX_INSTALLS) {
        s_install_stacks[s_installs] = stackTop;
        s_install_data[s_installs] = data;
    }
    ++s_installs;
}

void ERRF_ExceptionHandler(ERRF_ExceptionInfo *info, CpuRegisters *regs) {
    (void)info;
    (void)regs;
    abort();
}

void kj_crash_install(void);
void kj_crash_uninstall(void);
void kj_log(const char *fmt, ...) { (void)fmt; }

static void set_tls(unsigned id) {
    /* Non-NULL, unique per simulated thread. */
    s_current_tls = (void *)(uintptr_t)(0x10000u + id * 0x100u);
}

int main(void) {
    static ERRF_ExceptionData *by_id[32];

    /* More than the old 8 monotonic slots must all get distinct stacks. */
    for (unsigned id = 1; id <= 20; ++id) {
        set_tls(id);
        s_installs = 0;
        kj_crash_install();
        if (s_installs != 1u || s_install_stacks[0] == NULL || s_install_data[0] == NULL) {
            fprintf(stderr, "FAIL thread %u did not get a handler slot\n", id);
            return EXIT_FAILURE;
        }
        by_id[id] = s_install_data[0];
        for (unsigned prev = 1; prev < id; ++prev) {
            if (by_id[id] == by_id[prev]) {
                fprintf(stderr, "FAIL thread %u reused another thread's exception data\n", id);
                return EXIT_FAILURE;
            }
        }
    }
    void *tls1_data = by_id[1];

    /* Repeated install on the same thread reuses its slot. */
    set_tls(1);
    s_installs = 0;
    kj_crash_install();
    if (s_installs != 0u) {
        fprintf(stderr, "FAIL reinstall consumed a new slot\n");
        return EXIT_FAILURE;
    }

    /* Uninstall frees the slot for a new thread, which gets the same
     * exception-data storage back. */
    kj_crash_uninstall();
    set_tls(21);
    s_installs = 0;
    kj_crash_install();
    if (s_installs != 1u || s_install_data[0] != tls1_data || tls1_data == NULL) {
        fprintf(stderr, "FAIL recycled slot was not installed\n");
        return EXIT_FAILURE;
    }

    /* Release the earlier simulation threads before the 64-live test. */
    for (unsigned id = 1; id <= 21; ++id) {
        set_tls(id);
        kj_crash_uninstall();
    }

    /* 64 distinct live threads fit; a 65th is refused without clobbering. */
    static void *stacks[66];
    static ERRF_ExceptionData *datas[66];
    for (unsigned id = 1; id <= 65; ++id) {
        set_tls(100 + id);
        s_installs = 0;
        kj_crash_install();
        stacks[id] = s_installs > 0 ? s_install_stacks[0] : NULL;
        datas[id] = s_installs > 0 ? s_install_data[0] : NULL;
        if (id <= 64 && s_installs != 1u) {
            fprintf(stderr, "FAIL thread %u of 64 was refused (installs %u)\n", id, s_installs);
            return EXIT_FAILURE;
        }
        if (id == 65 && s_installs != 0u) {
            fprintf(stderr, "FAIL 65th thread overwrote a live handler\n");
            return EXIT_FAILURE;
        }
    }
    for (unsigned id = 1; id <= 64; ++id) {
        if (stacks[id] == NULL || datas[id] == NULL) {
            fprintf(stderr, "FAIL live thread %u lost its slot\n", id);
            return EXIT_FAILURE;
        }
        for (unsigned j = 1; j < id; ++j) {
            if (datas[id] == datas[j]) {
                fprintf(stderr, "FAIL threads %u and %u share exception data\n", id, j);
                return EXIT_FAILURE;
            }
        }
    }

    puts("PASS crash slots: 64 handles, reinstall reuse, uninstall recycling, overflow refusal");
    return EXIT_SUCCESS;
}
'''


def main() -> int:
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p5-crash-", dir=str(Path.home() / "scratch")) as tmp:
        root = Path(tmp)
        diag = root / "diagnostics"
        diag.mkdir()
        (root / "3ds.h").write_text(THREEDS_H, encoding="utf-8")
        (diag / "log.h").write_text("void kj_log(const char *fmt, ...);\n", encoding="utf-8")
        harness = root / "test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        exe = root / "test.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(root),
                        "-I", str(ROOT / "src"), str(harness),
                        str(ROOT / "src/diagnostics/crash.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
