#!/usr/bin/env python3
"""Host unit test for StackSize() units in src/compat/nitro/src/port_thread.c.

Compiles the real port_thread.c against small NitroSDK/platform stubs and
checks the stackSize argument passed to NitroPortPlatform_StartThread, whose
contract in port_platform.h (and both 3ds.c and host.c) is bytes.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]

NITRO_H = r'''
#ifndef TEST_NITRO_H
#define TEST_NITRO_H
#include <stdint.h>
typedef uint32_t u32;
typedef int BOOL;
#define TRUE 1
#define FALSE 0

typedef struct OSContext {
    u32 cpsr;
    u32 r[13];
    u32 lr;
    u32 pc_plus4;
    void *cp_context;
} OSContext;

typedef struct OSThread OSThread;
typedef struct OSThreadQueue { OSThread *head, *tail; } OSThreadQueue;
typedef struct OSThreadLink { OSThread *prev, *next; } OSThreadLink;
typedef struct OSMutex OSMutex;
typedef struct OSMutexQueue { OSMutex *head, *tail; } OSMutexQueue;

enum { OS_THREAD_STATE_READY = 1, OS_THREAD_STATE_TERMINATED = 5 };

struct OSThread {
    OSContext context;
    u32 state;
    OSThread *next;
    u32 id, priority;
    void *profiler;
    OSThreadQueue *queue;
    OSThreadLink link;
    OSMutex *mutex;
    OSMutexQueue mutexQueue;
    u32 stackTop;
    u32 stackBottom;
};

typedef void (*OSSwitchThreadCallback)(OSThread *, OSThread *);
typedef struct OSThreadInfo {
    int isNeedRescheduling;
    OSThread *current, *list;
    OSSwitchThreadCallback switchCallback;
} OSThreadInfo;

extern OSThreadQueue OSi_IrqThreadQueue;
extern OSThreadInfo OSi_ThreadInfo;
extern u32 OSi_PortCpsr;
void CP_SaveContext(void *ctx);
void CPi_RestoreContext(void *ctx);
void OS_ExitThread(void) __attribute__((noreturn));
#endif
'''

NITRO_PORT_H = r'''
#ifndef TEST_NITRO_PORT_H
#define TEST_NITRO_PORT_H
void NitroPort_Log(const char *fmt, ...);
int NitroPort_SaveContext(void *context);
void NitroPort_LoadContext(void *context);
#endif
'''

HARNESS = r'''
#include <nitro.h>
#include <nitro_port.h>
#include "port_platform.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

OSThreadQueue OSi_IrqThreadQueue;
OSThreadInfo OSi_ThreadInfo;
u32 OSi_PortCpsr;
void CP_SaveContext(void *ctx) { (void)ctx; }
void CPi_RestoreContext(void *ctx) { (void)ctx; }
void OS_ExitThread(void) { abort(); }
void NitroPort_Log(const char *fmt, ...) { (void)fmt; }

static u32 s_started_stack_size;
static unsigned s_starts;

NitroPortSignal *NitroPortPlatform_NewSignal(void) { return malloc(8); }
void NitroPortPlatform_Wait(NitroPortSignal *s) { (void)s; }
void NitroPortPlatform_Post(NitroPortSignal *s) { (void)s; }
int NitroPortPlatform_StartThread(void (*entry)(void *), void *arg, uint32_t stackSize) {
    (void)entry;
    (void)arg;
    s_started_stack_size = stackSize;
    ++s_starts;
    return 1;
}
void NitroPortPlatform_ExitThread(void) { abort(); }
uint64_t NitroPortPlatform_Nanoseconds(void) { return 0; }
void NitroPortPlatform_Sleep(uint32_t microseconds) { (void)microseconds; }

/* NitroPort_ThreadsInUse is exported for tests. */
int NitroPort_ThreadsInUse(void);

static OSThread s_threads[8];
static OSContext s_contexts[8];
static unsigned s_case;

static void check_stack(u32 bottom, u32 top, u32 expected) {
    OSThread *const new_thread = &s_threads[s_case];
    OSContext *const current_context = &s_contexts[s_case];
    ++s_case;

    new_thread->stackBottom = bottom;
    new_thread->stackTop = top;
    new_thread->context.pc_plus4 = 0x1004u;
    new_thread->state = OS_THREAD_STATE_READY;
    s_started_stack_size = 0xFFFFFFFFu;
    NitroPort_SaveContext(current_context);
    NitroPort_LoadContext(&new_thread->context);
    if (s_started_stack_size != expected) {
        fprintf(stderr, "FAIL StackSize: bottom %08x top %08x gave %lu bytes, expected %lu\n",
                (unsigned)bottom, (unsigned)top, (unsigned long)s_started_stack_size,
                (unsigned long)expected);
        exit(EXIT_FAILURE);
    }
}

int main(void) {
    /* OS_CreateThread stores stackBottom = stack and stackTop = stack -
     * stackSize, all in bytes. */
    check_stack(0x20008000u, 0x20007000u, 4096u);
    check_stack(0x20010000u, 0x20000000u, 0x10000u);
    check_stack(0x20100000u, 0x20000000u, 0x100000u);
    /* Inverted bounds are rejected rather than wrapped into a huge stack. */
    check_stack(0x20007000u, 0x20008000u, 0u);
    if (s_starts != 4u) {
        fprintf(stderr, "FAIL: expected 4 thread starts, got %u\n", s_starts);
        return EXIT_FAILURE;
    }
    puts("PASS StackSize: port_platform.h byte contract (4096, 64 KiB, 1 MiB, inverted)");
    return EXIT_SUCCESS;
}
'''


def main() -> int:
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p5-stack-", dir=str(Path.home() / "scratch")) as tmp:
        root = Path(tmp)
        (root / "nitro.h").write_text(NITRO_H, encoding="utf-8")
        (root / "nitro_port.h").write_text(NITRO_PORT_H, encoding="utf-8")
        harness = root / "test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        exe = root / "test.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(root),
                        "-I", str(ROOT / "src/compat/nitro/src"),
                        str(harness), str(ROOT / "src/compat/nitro/src/port_thread.c"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
