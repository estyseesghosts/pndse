#!/usr/bin/env python3
"""A3#12 regression for P8's incremental H-blank dispatch in port_os.c.

Compiles the real interrupt/H-blank walk section against recording spies and
compares the full dispatch trace (order and totals of GXFIFO refresh, line
262, per-line register keep, DMA, IRQ handler and deferred thread switch)
against a monolithic reference, for chunk sizes 1, 7, 16 and 192.
"""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"
BEGIN = "/* ------------------------------------------------------------- interrupts */"
END = "/* The V-blanks so far (StartVBlank)"

CODE = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int BOOL;
#define TRUE 1
#define FALSE 0

#define NITRO_PORT_SCREEN_H 192
#define NITRO_PORT_IRQ_BITS 32
#define NITRO_PORT_CYCLES_PER_FRAME 558566ull
#define REG_GX_DISPSTAT_HBLK_MASK 0x0004u
#define REG_GX_DISPSTAT_HBI_MASK 0x0008u
#define OS_IE_H_BLANK 0x0002u
#define HW_PSR_SYS_MODE 0x1Fu
#define HW_PSR_IRQ_DISABLE 0x80u
#define HW_PSR_CPU_MODE_MASK 0x1Fu
#define HW_PSR_IRQ_MODE 0x12u
#define PORT_NOW() 0ull

typedef struct { u64 ticks; u32 calls; } NitroPortIrqTime;
typedef struct {
    u32 serial;
    BOOL active;
    uint8_t regs[2][NITRO_PORT_SCREEN_H][64];
} NitroLineRegs;

static u32 OSi_PortCpsr = HW_PSR_SYS_MODE;
static u16 reg_OS_IF, reg_OS_IE, reg_OS_IME, reg_GX_VCOUNT, reg_GX_DISPSTAT;
static unsigned char NitroPort_IoReg[0x1000];
NitroLineRegs NitroPort_LineRegs;
BOOL NitroPort_IrqSwitchWanted;
int NitroPort_IrqSwitchDeferred;

#define TRACE_MAX 4096
static char s_trace[TRACE_MAX][64];
static char s_ref_trace[TRACE_MAX][64];
static char (*s_active_trace)[64] = s_trace;
static unsigned s_trace_n;

static void trace(const char *fmt, unsigned a) {
    if (s_trace_n < TRACE_MAX) {
        snprintf(s_active_trace[s_trace_n], sizeof(s_active_trace[0]), fmt, a);
    }
    ++s_trace_n;
}
static void line_regs_keep(NitroLineRegs *lines, int y, const uint8_t *io) {
    (void)io;
    trace("keep:%d", (unsigned)y);
    lines->active = 1;
}
void NitroPort_GxRefresh(void) { trace("refresh", 0u); }
void NitroPort_DmaHBlank(void) { trace("dma", 0u); }
BOOL NitroPort_DmaHBlankArmed(void) { return TRUE; }
void NitroPort_IrqThreadSwitch(void) { trace("switch", 0u); }
void OS_IrqHandler(void) {
    const u32 pending = reg_OS_IE & reg_OS_IF;
    const unsigned bit = pending != 0u ? (unsigned)__builtin_ctz(pending) : 0u;
    trace("irq:%u", bit);
    reg_OS_IF &= ~pending;
    NitroPort_IrqSwitchWanted = 1;
}
void NitroPort_Log(const char *fmt, ...) { (void)fmt; }

$BODY

static void clear_trace(void) { s_trace_n = 0u; }

static void reset_hw(void) {
    reg_OS_IF = 0u;
    reg_OS_IE = OS_IE_H_BLANK;
    reg_OS_IME = 1u;
    reg_GX_VCOUNT = 17u;
    reg_GX_DISPSTAT = REG_GX_DISPSTAT_HBI_MASK;
    OSi_PortCpsr = HW_PSR_SYS_MODE;
    NitroPort_IrqSwitchWanted = 0;
    NitroPort_IrqSwitchDeferred = 0;
    NitroPort_LineRegs.serial = 0u;
    NitroPort_LineRegs.active = 0;
}

/* The monolithic reference order, in the same sequence as the original walk. */
static void reference_walk(void) {
    trace("refresh", 0u);
    trace("irq:%u", (unsigned)__builtin_ctz(OS_IE_H_BLANK));
    for (int y = 0; y < NITRO_PORT_SCREEN_H; ++y) {
        trace("keep:%d", (unsigned)y);
        trace("dma", 0u);
        trace("irq:%u", (unsigned)__builtin_ctz(OS_IE_H_BLANK));
    }
    trace("switch", 0u);
}

static int compare_trace(const char *label) {
    const unsigned actual_n = s_trace_n;
    s_active_trace = s_ref_trace;
    s_trace_n = 0u;
    reference_walk();
    const unsigned ref_n = s_trace_n;
    s_active_trace = s_trace;
    s_trace_n = actual_n;
    if (actual_n != ref_n) {
        printf("FAIL %s: %u events, expected %u\n", label, actual_n, ref_n);
        return 1;
    }
    for (unsigned i = 0; i < ref_n; ++i) {
        if (strcmp(s_trace[i], s_ref_trace[i]) != 0) {
            printf("FAIL %s: event %u '%s' != '%s'\n", label, i, s_trace[i], s_ref_trace[i]);
            return 1;
        }
    }
    return 0;
}

int main(void) {
    const int chunks[] = {1, 7, 16, 192};
    for (unsigned c = 0; c < sizeof(chunks) / sizeof(chunks[0]); ++c) {
        reset_hw();
        clear_trace();
        NitroPort_HBlankLinesBegin();
        unsigned steps = 0;
        while (NitroPort_HBlankLinesStep(chunks[c])) {
            ++steps;
            if (steps > 500u) {
                printf("FAIL chunk %d: stepper did not finish\n", chunks[c]);
                return 1;
            }
        }
        if (compare_trace("order")) {
            return 1;
        }
        if (reg_GX_VCOUNT != 17u || (reg_GX_DISPSTAT & REG_GX_DISPSTAT_HBLK_MASK) != 0u ||
            (reg_OS_IF & OS_IE_H_BLANK) != 0u || NitroPort_IrqSwitchDeferred != 0u) {
            printf("FAIL chunk %d: finish did not restore flags\n", chunks[c]);
            return 1;
        }
        NitroPortIrqTime by_bit[NITRO_PORT_IRQ_BITS];
        NitroPort_HBlankIrqByBit(by_bit);
        printf("PASS incremental H-blank chunk %d: %u dispatches, %u events, "
               "irq bit %u called %u\n", chunks[c], steps, s_trace_n,
               (unsigned)__builtin_ctz(OS_IE_H_BLANK), by_bit[1].calls);
        /* One more step after the walk finished must be a no-op. */
        clear_trace();
        if (NitroPort_HBlankLinesStep(chunks[c]) || s_trace_n != 0u) {
            printf("FAIL chunk %d: step after finish did work\n", chunks[c]);
            return 1;
        }
    }
    /* NitroPort_HBlankLines drives the same stepper with its default chunk. */
    reset_hw();
    clear_trace();
    NitroPort_HBlankLines();
    if (compare_trace("NitroPort_HBlankLines")) {
        return 1;
    }
    puts("PASS H-blank order and totals across chunk sizes");
    return 0;
}
"""


def main() -> int:
    source = (ROOT / "src/compat/nitro/src/port_os.c").read_text(encoding="utf-8")
    body = source[source.index(BEGIN):source.index(END)]
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-hblank-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        src = tmp / "hblank.c"
        exe = tmp / "hblank.exe"
        src.write_text(CODE.replace("$BODY", body), encoding="utf-8")
        result = subprocess.run([CC, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                                 "-o", str(exe), str(src)],
                                capture_output=True, text=True, check=False)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return 1
        result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(result.stdout)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
