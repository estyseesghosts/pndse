#!/usr/bin/env python3
"""A3#12 host reproduction for PNDSE-W2B: the RTC offset snapshot.

Compiles the real port_rtc.c, port_arm7.c and port_timer.c against a fixture
clock (fake time/localtime via --wrap, fake NitroPortPlatform_Nanoseconds) and
drives the RTC command path with a shifted host wall clock, elapsed monotonic
time and a simulated HOME/sleep restore. With --baseline it runs the exact same
harness against @- to reproduce the day/night jump first.

    python3 tests/native/w2b_rtc_snapshot_test.py
    python3 tests/native/w2b_rtc_snapshot_test.py --baseline
"""

import argparse
import calendar
from datetime import datetime, timezone
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = Path.home() / "scratch"
BOOT = calendar.timegm((2026, 12, 28, 8, 0, 0))
OFFSET = 3 * 86400 + 5 * 3600 + 17 * 60
WALL_SHIFT = 2 * 86400 + 3600
ELAPSED0 = 37
ELAPSED1 = 7200
SUSPEND = 3600
RESUME = 1800
PARAMS = (BOOT, OFFSET, 1, WALL_SHIFT, ELAPSED0, ELAPSED1, SUSPEND, RESUME)

NITRO_H = r"""
#ifndef W2B_TEST_NITRO_H
#define W2B_TEST_NITRO_H
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64 __attribute__((aligned(4)));
typedef int64_t s64 __attribute__((aligned(4)));
typedef int BOOL;
#define TRUE 1
#define FALSE 0
typedef volatile u16 REGType16v;
extern u16 s_count_regs[4], s_control_regs[4];
#define REG_TM0CNT_L_ADDR 0u
#define REG_TM0CNT_H_ADDR 0u
#define REG_COUNT(i) s_count_regs[i]
#define REG_CONTROL(i) s_control_regs[i]
#define OS_IE_TIMER0 (1u << 3)
extern volatile u32 reg_OS_IE, reg_OS_IF;
extern volatile u16 reg_GX_VCOUNT;
#define RTC_PXI_COMMAND_MASK 0x00007f00u
#define RTC_PXI_COMMAND_SHIFT 8
#define RTC_PXI_COMMAND_RESET 0x00
#define RTC_PXI_COMMAND_SET_HOUR_FORMAT 0x01
#define RTC_PXI_COMMAND_READ_DATETIME 0x10
#define RTC_PXI_COMMAND_READ_DATE 0x11
#define RTC_PXI_COMMAND_READ_TIME 0x12
#define RTC_PXI_COMMAND_READ_STATUS1 0x16
#define RTC_PXI_COMMAND_READ_STATUS2 0x17
#define RTC_PXI_RESULT_SUCCESS 0u
#define RTC_PXI_RESULT_INVALID_COMMAND 1u
#define RTC_PXI_RESULT_FATAL_ERROR 4u
#define PXI_FIFO_TAG_FS 11
#define PXI_FIFO_TAG_RTC 5
#define PXI_FIFO_TAG_PM 8
#define PXI_FIFO_TAG_TOUCHPANEL 6
#define PXI_FIFO_TAG_SOUND 7
typedef struct { u8 year, month, day, week; } RTCRawDate;
typedef struct { u8 hour, afternoon, minute, second; } RTCRawTime;
typedef union RTCRawData {
    struct { RTCRawDate date; RTCRawTime time; } t;
    u32 words[2];
} RTCRawData;
typedef struct { u32 real_time_clock[4]; } OSSystemWork;
OSSystemWork *OS_GetSystemWork(void);
void PXI_Init(void);
#endif
"""

NITRO_PORT_H = r"""
#ifndef W2B_TEST_NITRO_PORT_H
#define W2B_TEST_NITRO_PORT_H
#include <nitro.h>
typedef void (*NitroPortArm7Handler)(int tag, u32 data, BOOL err);
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err);
void NitroPort_SetArm7Handler(int tag, NitroPortArm7Handler handler);
int NitroPort_Unimplemented(const char *what);
void NitroPort_Log(const char *fmt, ...);
void NitroPort_ResetPmState(void);
void NitroPort_ResetTouchState(void);
void NitroPort_ResetSoundState(void);
void NitroPort_InitArm7Services(void);
void NitroPort_HandleRtc(int tag, u32 data, BOOL err);
u64 NitroPort_Cycles(void);
void NitroPort_SyncTimers(void);
void NitroPort_TimerClockRestore(void);
uint64_t NitroPortPlatform_Nanoseconds(void);
#endif
"""

HARNESS = r"""
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <nitro.h>
#include <nitro_port.h>
#include "runtime/kj_port.h"

static time_t s_wall;
static uint64_t s_monotonic_ns;
static int s_hook_calls;
static int s_hook_result;
static int64_t s_hook_offset;
static OSSystemWork s_work;
static u32 s_reply;
static int s_replies;
u16 s_count_regs[4], s_control_regs[4];
volatile u32 reg_OS_IE, reg_OS_IF;
volatile u16 reg_GX_VCOUNT;

time_t __wrap_time(time_t *t) {
    if (t != NULL) {
        *t = s_wall;
    }
    return s_wall;
}

struct tm *__wrap_localtime(const time_t *t) { return gmtime(t); }

uint64_t NitroPortPlatform_Nanoseconds(void) { return s_monotonic_ns; }
OSSystemWork *OS_GetSystemWork(void) { return &s_work; }
void PXI_Init(void) {}
void NitroPort_SetArm7Handler(int tag, NitroPortArm7Handler handler) {
    (void)tag;
    (void)handler;
}
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err) {
    if (tag != PXI_FIFO_TAG_RTC || err) {
        abort();
    }
    s_reply = data;
    ++s_replies;
}
int NitroPort_Unimplemented(const char *what) {
    (void)what;
    return 0;
}
void NitroPort_Log(const char *fmt, ...) { (void)fmt; }
void NitroPort_ResetPmState(void) {}
void NitroPort_ResetTouchState(void) {}
void NitroPort_ResetSoundState(void) {}
void NitroPort_HandleCard(int tag, u32 data, BOOL err) { (void)tag; (void)data; (void)err; }
void NitroPort_HandlePm(int tag, u32 data, BOOL err) { (void)tag; (void)data; (void)err; }
void NitroPort_HandleTp(int tag, u32 data, BOOL err) { (void)tag; (void)data; (void)err; }
void NitroPort_HandleSound(int tag, u32 data, BOOL err) { (void)tag; (void)data; (void)err; }

#ifdef W2B_HAS_HOOK
static bool save_rtc_offset(int64_t *out) {
    ++s_hook_calls;
    if (s_hook_result) {
        *out = s_hook_offset;
    }
    return s_hook_result != 0;
}
#endif

const kj_port_desc kj_port = {
    .name = "w2b-test",
#ifdef W2B_HAS_HOOK
    .save_rtc_offset = save_rtc_offset,
#endif
};

static unsigned int bcd2(u8 byte) {
    return (unsigned int)(byte >> 4) * 10u + (unsigned int)(byte & 0xFu);
}

static void send(const char *label, u32 command) {
    RTCRawData *raw = (RTCRawData *)s_work.real_time_clock;
    const int before = s_replies;

    memset(raw, 0, sizeof(*raw));
    NitroPort_HandleRtc(PXI_FIFO_TAG_RTC, command << RTC_PXI_COMMAND_SHIFT, FALSE);
    if (s_replies != before + 1 || (s_reply & 0xffu) != RTC_PXI_RESULT_SUCCESS) {
        fprintf(stderr, "FAIL %s: replies=%d status=%u\n", label, s_replies - before,
                (unsigned)(s_reply & 0xffu));
        exit(2);
    }
    printf("RTC %s %u %u %u %u %u %u %u\n", label,
           bcd2(raw->t.date.year), bcd2(raw->t.date.month), bcd2(raw->t.date.day),
           bcd2(raw->t.time.hour), bcd2(raw->t.time.minute), bcd2(raw->t.time.second),
           (unsigned)raw->t.date.week);
}

int main(int argc, char **argv) {
    long long boot, offset, hook, wall_shift, elapsed0, elapsed1, suspend, resume;

    if (argc != 9) {
        fprintf(stderr, "usage: %s boot offset hook wall_shift elapsed0 elapsed1 suspend resume\n",
                argv[0]);
        return 2;
    }
    boot = atoll(argv[1]);
    offset = atoll(argv[2]);
    hook = atoll(argv[3]);
    wall_shift = atoll(argv[4]);
    elapsed0 = atoll(argv[5]);
    elapsed1 = atoll(argv[6]);
    suspend = atoll(argv[7]);
    resume = atoll(argv[8]);

    s_wall = (time_t)boot;
    s_monotonic_ns = 0;
    s_hook_result = (int)hook;
    s_hook_offset = (int64_t)offset;

    NitroPort_InitArm7Services();
    NitroPort_SyncTimers();
    printf("HOOK_CALLS %d\n", s_hook_calls);

    s_monotonic_ns += (uint64_t)elapsed0 * 1000000000ULL;
    send("T0", RTC_PXI_COMMAND_READ_DATETIME);

    s_wall += (time_t)wall_shift;
    send("T1", RTC_PXI_COMMAND_READ_DATETIME);

    s_monotonic_ns += (uint64_t)elapsed1 * 1000000000ULL;
    send("T2", RTC_PXI_COMMAND_READ_DATETIME);

    /* HOME/sleep: the game thread is parked while the raw clock runs on. */
    NitroPort_SyncTimers();
    s_monotonic_ns += (uint64_t)suspend * 1000000000ULL;
    s_wall += 86400;
    NitroPort_TimerClockRestore();
    send("T3", RTC_PXI_COMMAND_READ_DATETIME);

    s_monotonic_ns += (uint64_t)resume * 1000000000ULL;
    NitroPort_SyncTimers();
    send("T4", RTC_PXI_COMMAND_READ_DATETIME);
    send("T4_DATE", RTC_PXI_COMMAND_READ_DATE);
    send("T4_TIME", RTC_PXI_COMMAND_READ_TIME);
    return 0;
}
"""


def command(*args):
    result = subprocess.run([str(a) for a in args], cwd=ROOT, text=True, capture_output=True)
    if result.returncode != 0:
        print("FAIL command:", " ".join(str(a) for a in args), flush=True)
        print(result.stdout, end="", flush=True)
        print(result.stderr, end="", flush=True)
    return result


def current_or_baseline(tmp: Path, baseline: bool):
    paths = {
        "rtc": "src/compat/nitro/src/port_rtc.c",
        "arm7": "src/compat/nitro/src/port_arm7.c",
        "timer": "src/compat/nitro/src/port_timer.c",
    }
    out = {}
    for key, rel in paths.items():
        if baseline:
            res = command("jj", "file", "show", "--no-pager", "--color=never", "-r", "@-", rel)
            if res.returncode != 0:
                raise SystemExit(f"FAIL baseline: cannot read {rel} from @-")
            text = res.stdout
        else:
            text = (ROOT / rel).read_text(encoding="utf-8")
        out[key] = text
    # The timer body is compiled verbatim; only the register macros are
    # redirected onto local arrays, as in p8_timer_reciprocal_test.py.
    timer = out["timer"]
    timer_lines = []
    for line in timer.splitlines():
        if line.startswith("#include"):
            continue
        if line.startswith("#define REG_COUNT("):
            timer_lines.append("#define REG_COUNT(i) s_count_regs[i]")
            continue
        if line.startswith("#define REG_CONTROL("):
            timer_lines.append("#define REG_CONTROL(i) s_control_regs[i]")
            continue
        timer_lines.append(line)
    timer_src = tmp / "port_timer_body.c"
    timer_src.write_text("#include <nitro.h>\n#include <nitro_port.h>\n" +
                         "\n".join(timer_lines) + "\n", encoding="utf-8")
    for key in ("rtc", "arm7"):
        (tmp / (key + ".c")).write_text(out[key], encoding="utf-8")
    return out


def run_case(tmp: Path, baseline: bool, has_hook: bool, params):
    cc = os.environ.get("CC", "gcc")
    harness_c = tmp / "harness.c"
    harness_c.write_text(HARNESS, encoding="utf-8")
    (tmp / "nitro.h").write_text(NITRO_H, encoding="utf-8")
    (tmp / "nitro_port.h").write_text(NITRO_PORT_H, encoding="utf-8")
    (tmp / "nitro" / "rtc" / "common").mkdir(parents=True, exist_ok=True)
    (tmp / "nitro" / "rtc" / "common" / "fifo.h").write_text("/* stub */\n", encoding="utf-8")
    (tmp / "nitro" / "rtc" / "common" / "type.h").write_text("/* stub */\n", encoding="utf-8")

    exe = tmp / ("rtc_" + ("base" if baseline else "fix") + ("_hook" if has_hook else "_null"))
    args = [
        cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
        "-I", tmp.as_posix(),
        "-I", (ROOT / "src").as_posix(),
        "-I", (ROOT / "src/compat/nitro/src").as_posix(),
        "-Wl,--wrap=time,--wrap=localtime",
    ]
    if has_hook:
        args.append("-DW2B_HAS_HOOK")
    args += [str(harness_c), str(tmp / "rtc.c"), str(tmp / "arm7.c"),
             str(tmp / "port_timer_body.c"), "-o", str(exe)]
    res = command(*args)
    if res.returncode != 0:
        raise SystemExit(1)
    res = command(exe, *[str(p) for p in params])
    if res.returncode != 0:
        raise SystemExit(1)
    samples = {}
    hook_calls = None
    for line in res.stdout.splitlines():
        parts = line.split()
        if parts[0] == "HOOK_CALLS":
            hook_calls = int(parts[1])
        elif parts[0] == "RTC":
            fields = tuple(int(x) for x in parts[2:])
            samples[parts[1]] = fields
    return hook_calls, samples


def fields_at(epoch: int):
    dt = datetime.fromtimestamp(epoch, timezone.utc)
    wday = (dt.weekday() + 1) % 7
    return (dt.year % 100, dt.month, dt.day, dt.hour, dt.minute, dt.second, wday)


def check(label: str, hook_calls, samples, expect_hook, epoch0):
    t0 = epoch0 + ELAPSED0
    t1 = t0
    t2 = t1 + ELAPSED1
    t3 = t2
    t4 = t3 + RESUME
    expected = {
        "T0": fields_at(t0),
        "T1": fields_at(t1),
        "T2": fields_at(t2),
        "T3": fields_at(t3),
        "T4": fields_at(t4),
    }
    if hook_calls != expect_hook:
        print(f"FAIL {label}: hook calls {hook_calls}, expected {expect_hook}", flush=True)
        return False
    for name, want in expected.items():
        if samples.get(name) != want:
            print(f"FAIL {label} {name}: got {samples.get(name)}, expected {want}", flush=True)
            return False
    date_fields = fields_at(t4)
    time_fields = fields_at(t4)
    if samples.get("T4_DATE") != date_fields[:3] + (0, 0, 0, date_fields[6]):
        print(f"FAIL {label} T4_DATE: got {samples.get('T4_DATE')}", flush=True)
        return False
    if samples.get("T4_TIME") != (0, 0, 0) + time_fields[3:6] + (0,):
        print(f"FAIL {label} T4_TIME: got {samples.get('T4_TIME')}", flush=True)
        return False
    print(f"PASS {label}: epoch={epoch0}, wall shift +{WALL_SHIFT}s, "
          f"monotonic +{ELAPSED0}+{ELAPSED1}+{RESUME}s, suspend -{SUSPEND}s -> {t4}", flush=True)
    return True


def source_checks(sources):
    rtc = sources["rtc"]
    arm7 = sources["arm7"]
    port_h = (ROOT / "src/runtime/kj_port.h").read_text(encoding="utf-8")
    fails = []
    if re.search(r"\btime\s*\(\s*NULL\s*\)", rtc):
        fails.append("port_rtc.c still reads time(NULL) per command")
    if "localtime(" not in rtc:
        fails.append("port_rtc.c no longer formats the derived time")
    if "NitroPort_Cycles()" not in rtc:
        fails.append("port_rtc.c does not use the adjusted monotonic clock")
    if "NitroPort_RtcSetEpoch" not in arm7 or "save_rtc_offset" not in arm7:
        fails.append("port_arm7.c does not snapshot the save offset at boot")
    if "bool (*save_rtc_offset)(int64_t *out_seconds);" not in port_h:
        fails.append("kj_port.h lacks the save_rtc_offset hook")
    if "firmware.rtcOffset" in arm7 or "rtcOffset" in rtc:
        fails.append("unrelated firmware rtcOffset leaked into the RTC path")
    return fails


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", action="store_true",
                        help="run the same harness against @- to reproduce the jump")
    args = parser.parse_args()
    SCRATCH.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="pndse-w2b-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        sources = current_or_baseline(tmp, args.baseline)

        if args.baseline:
            hook_calls, samples = run_case(tmp, True, False, (BOOT, OFFSET, 1, *PARAMS[3:]))
            t0 = fields_at(BOOT)
            t1 = fields_at(BOOT + WALL_SHIFT)
            t2 = fields_at(BOOT + WALL_SHIFT)
            t3 = fields_at(BOOT + WALL_SHIFT + 86400)
            if hook_calls != 0 or samples.get("T0") != t0 or samples.get("T1") != t1 or \
                    samples.get("T2") != t2 or samples.get("T3") != t3 or \
                    samples.get("T4") != t3:
                print(f"FAIL baseline reproduction: hook={hook_calls} T0={samples.get('T0')} "
                      f"T1={samples.get('T1')} T2={samples.get('T2')} T3={samples.get('T3')}",
                      flush=True)
                return 1
            print("REPRO (pre-fix): wall shift +{}s jumped T0 {} -> T1 {}; "
                  "the sleep wall day also jumped T2 {} -> T3 {}; "
                  "hook never called; FAILED as expected".format(
                      WALL_SHIFT, t0, t1, t2, t3), flush=True)
            return 0

        failures = source_checks(sources)
        # True offset path: epoch = boot wall - offset.
        hook_calls, samples = run_case(tmp, False, True, PARAMS)
        if not check("offset snapshot", hook_calls, samples, 1, BOOT - OFFSET):
            failures.append("offset snapshot")
        # False fallback path: hook present but returns false.
        fallback = (BOOT, OFFSET, 0, *PARAMS[3:])
        hook_calls, samples = run_case(tmp, False, True, fallback)
        if not check("false-fallback snapshot", hook_calls, samples, 1, BOOT):
            failures.append("false-fallback snapshot")
        # Unset hook: zero-default kj_port_desc must freeze at boot wall clock.
        hook_calls, samples = run_case(tmp, False, False, fallback)
        if not check("unset-hook zero default", hook_calls, samples, 0, BOOT):
            failures.append("unset-hook zero default")

        if failures:
            for item in failures:
                print("FAIL", item, flush=True)
            return 1
        print("PASS W2B RTC offset snapshot: A3#12 reproduction now passes on both paths "
              "and suspend/resume holds", flush=True)
        return 0


if __name__ == "__main__":
    sys.exit(main())
