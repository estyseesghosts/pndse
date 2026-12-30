#!/usr/bin/env python3
"""A3#12 regression for P8's reciprocal timer divisors in port_timer.c.

Compiles the real port_timer.c body against a fixture clock, then checks:

* NitroPort_SyncTimers is tick-for-tick identical to an exact-division
  reference across all four prescalers and 16 cycle deltas (including >2^32);
* the runtime prescaler and V-count division operators are gone from the
  production sync path (the negative check that fails without the fix).
"""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"

CODE = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
typedef volatile u16 REGType16v;
#define REG_TM0CNT_L_ADDR 0u
#define REG_TM0CNT_H_ADDR 0u
#define OS_IE_TIMER0 1u
static u16 s_count_regs[4], s_control_regs[4];
static u16 reg_OS_IE, reg_OS_IF, reg_GX_VCOUNT;
u64 NitroPortPlatform_Nanoseconds(void) { return 0ull; }
$BODY

static u64 fake_now;
static u64 clock_source(void) { return fake_now; }

static const u32 ref_prescale[4] = {1, 64, 256, 1024};
static u16 ref_count[4], ref_control[4];
static u64 ref_last[4];
static u64 ref_count_one(int i, u64 counts) {
    u32 irq = (u32)OS_IE_TIMER0 << i;
    BOOL wantsIrq = (ref_control[i] & TMCNT_IRQ) && (reg_OS_IE & irq);
    u64 used = 0;
    while (counts > 0) {
        u32 toOverflow = 0x10000u - ref_count[i];
        if (counts < toOverflow) {
            ref_count[i] += (u32)counts;
            used += counts;
            break;
        }
        if (wantsIrq && (reg_OS_IF & irq)) {
            ref_count[i] += toOverflow - 1u;
            used += toOverflow - 1u;
            break;
        }
        counts -= toOverflow;
        used += toOverflow;
        ref_count[i] = sTimers[i].reload;
        if (ref_control[i] & TMCNT_IRQ) {
            reg_OS_IF |= irq;
        }
        if (i < 3 && (ref_control[i + 1] & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                         (TMCNT_ENABLE | TMCNT_CASCADE)) {
            (void)ref_count_one(i + 1, 1);
        }
        if (!wantsIrq && counts > 0) {
            u64 period = 0x10000u - sTimers[i].reload;
            u64 whole = counts / period;
            if (whole > 0 && i < 3 &&
                (ref_control[i + 1] & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                    (TMCNT_ENABLE | TMCNT_CASCADE)) {
                (void)ref_count_one(i + 1, whole);
            }
            counts -= whole * period;
            used += whole * period;
        }
    }
    return used;
}

int main(void) {
    const u64 deltas[] = {0ull, 1ull, 63ull, 64ull, 65ull, 255ull, 256ull, 257ull,
                          1023ull, 1024ull, 1025ull, 100000ull, 558566ull,
                          20000000ull, 1000000000ull, 0x1FFFFFFFFull};
    const unsigned n = sizeof(deltas) / sizeof(deltas[0]);
    NitroPort_SetClockSource(clock_source);
    NitroPort_VBlankStarts();
    for (unsigned p = 0; p < 4u; ++p) {
        for (unsigned d = 0; d < n; ++d) {
            fake_now = 0ull;
            NitroPort_SetClockSource(clock_source);
            NitroPort_TimerSetReload(0, 0x1234u);
            NitroPort_TimerSetControl(0, (u16)(TMCNT_ENABLE | p));
            const u64 delta = deltas[d];
            fake_now = delta;
            for (int i = 0; i < 4; ++i) {
                sTimers[i].last = 0ull;
                sTimers[i].counter = sTimers[i].reload;
                ref_control[i] = sTimers[i].control;
                ref_count[i] = sTimers[i].counter;
                ref_last[i] = 0ull;
            }
            reg_OS_IE = 0u;
            reg_OS_IF = 0u;
            NitroPort_SyncTimers();
            for (int i = 0; i < 4; ++i) {
                if (!(sTimers[i].control & TMCNT_ENABLE) ||
                    (sTimers[i].control & TMCNT_CASCADE) || delta == 0ull) {
                    continue;
                }
                const u64 counts = delta / ref_prescale[p];
                const u64 used = ref_count_one(i, counts);
                if (used > 0ull) {
                    ref_last[i] = used * ref_prescale[p];
                }
            }
            const u16 want_vcount =
                (u16)((192u + (delta / CYCLES_PER_LINE) % LINES_PER_FRAME) % LINES_PER_FRAME);
            if (sTimers[0].counter != ref_count[0] || reg_GX_VCOUNT != want_vcount ||
                sTimers[0].last != ref_last[0]) {
                printf("FAIL timer: prescaler %u delta %llu counter %u vs %u "
                       "vcount %u vs %u last %llu vs %llu\n",
                       p, (unsigned long long)delta, sTimers[0].counter, ref_count[0],
                       reg_GX_VCOUNT, want_vcount, (unsigned long long)sTimers[0].last,
                       (unsigned long long)ref_last[0]);
                return 1;
            }
        }
    }
    printf("PASS timer parity: %u prescaler/delta cases\n", 4u * n);
    return 0;
}
"""


def main() -> int:
    source = (ROOT / "src/compat/nitro/src/port_timer.c").read_text(encoding="utf-8")
    lines = []
    for line in source.splitlines():
        if line.startswith("#include"):
            continue
        if line.startswith("#define REG_COUNT("):
            lines.append("#define REG_COUNT(i) s_count_regs[i]")
            continue
        if line.startswith("#define REG_CONTROL("):
            lines.append("#define REG_CONTROL(i) s_control_regs[i]")
            continue
        lines.append(line)
    body = "\n".join(lines)
    if "/ div" in body or "/ CYCLES_PER_LINE" in body or "sPrescale[" in body:
        print("FAIL reciprocal: runtime prescaler or V-count division still present")
        return 1
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-timer-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        src = tmp / "timer.c"
        exe = tmp / "timer.exe"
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
