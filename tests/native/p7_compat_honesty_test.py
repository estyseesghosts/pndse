#!/usr/bin/env python3
"""Host tests for the P7 compatibility-honesty fixes.

Compiles the real compat C files against minimal NitroSDK harnesses and
checks every documented return value, once-log and failure propagation.
Run from the repository root: python3 tests/native/p7_compat_honesty_test.py
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
COMPAT = ROOT / "src/compat/nitro/src"
STUBS = ROOT / "src/compat/stubs"
sys.path.insert(0, str(ROOT / "tests/native"))
import p2_save_durability_test as p2  # noqa: E402  (reuses its NitroSDK card stubs)

SCRATCH = Path.home() / "scratch"


def build(tmp, sources, name, extra_flags=()):
    exe = tmp / name
    args = ["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-I", tmp.as_posix(), "-I", (ROOT / "src/compat/nitro/include").as_posix()]
    args += list(extra_flags)
    args += [str(s) for s in sources]
    args += ["-o", exe.as_posix()]
    subprocess.run(args, cwd=ROOT, check=True)
    return exe


def run(exe, args=()):
    proc = subprocess.run([exe.as_posix(), *args], cwd=ROOT, text=True, capture_output=True)
    if proc.returncode != 0:
        raise SystemExit(f"FAIL {exe.name} (rc={proc.returncode})\n{proc.stdout}{proc.stderr}")
    return proc.stdout


def common_nitro():
    return r"""
#ifndef TEST_NITRO_H
#define TEST_NITRO_H
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef volatile u16 vu16;
typedef volatile u32 vu32;
typedef uint64_t u64;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
#define OS_IE_FIFO_RECV (1u << 2)
typedef int OSIntrMode;
"""


def common_port():
    return r"""
#ifndef TEST_NITRO_PORT_H
#define TEST_NITRO_PORT_H
#include <nitro.h>
void NitroPort_Log(const char *fmt, ...);
int NitroPort_Unimplemented(const char *what);
BOOL NitroPort_WasReported(const char *what);
void NitroPort_RaiseIrq(u32 mask);
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err);
void NitroPort_MemoryWritten(const void *p, unsigned n);
void NitroPort_GxRefresh(void);
"""


def test_pxi():
    nitro = common_nitro() + r"""
#define PXI_MAX_FIFO_TAG 32
#define PXI_FIFO_SUCCESS 0
#define PXI_FIFO_FAIL_SEND_ERR (-1)
typedef enum { PXI_PROC_ARM9 = 0, PXI_PROC_ARM7 = 1 } PXIProc;
typedef void (*PXIFifoEmtpyCallback)(void);
typedef enum {
    PXI_FIFO_TAG_EX = 0, PXI_FIFO_TAG_USER_0, PXI_FIFO_TAG_USER_1,
    PXI_FIFO_TAG_SYSTEM, PXI_FIFO_TAG_NVRAM, PXI_FIFO_TAG_RTC,
    PXI_FIFO_TAG_TOUCHPANEL, PXI_FIFO_TAG_SOUND, PXI_FIFO_TAG_PM,
    PXI_FIFO_TAG_MIC, PXI_FIFO_TAG_WM, PXI_FIFO_TAG_FS, PXI_FIFO_TAG_OS,
    PXI_FIFO_TAG_CTRDG, PXI_FIFO_TAG_CARD, PXI_FIFO_TAG_WVR,
    PXI_FIFO_TAG_CTRDG_Ex, PXI_FIFO_TAG_CTRDG_PHI
} PXIFifoTag;
typedef union {
    struct { u32 tag:5; u32 err:1; u32 data:26; } e;
    u32 raw;
} PXIFifoMessage;
typedef void (*PXIFifoCallback)(PXIFifoTag tag, u32 data, BOOL err);
typedef struct { u32 pxiHandleChecker[2]; } OSSystemWork;
extern OSSystemWork sSystemWork;
OSSystemWork *OS_GetSystemWork(void);
OSIntrMode OS_DisableInterrupts(void);
OSIntrMode OS_RestoreInterrupts(OSIntrMode mode);
u32 OS_ResetRequestIrqMask(u32 mask);
u32 OS_SetIrqFunction(u32 mask, void (*fn)(void));
u32 OS_EnableIrqMask(u32 mask);
void PXI_Init(void);
void PXI_InitFifo(void);
void PXI_SetFifoRecvCallback(int fifotag, PXIFifoCallback cb);
int PXI_SendWordByFifo(int fifotag, u32 data, BOOL err);
void PXIi_HandlerRecvFifoNotEmpty(void);
#endif
"""
    port = common_port() + r"""
typedef void (*NitroPortArm7Handler)(int tag, u32 data, BOOL err);
void NitroPort_SetArm7Handler(int tag, NitroPortArm7Handler handler);
#endif
"""
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <nitro.h>
#include <nitro_port.h>

OSSystemWork sSystemWork;
static int sCallbackCalls, sLastTag, sLastErr, sLogs;
static u32 sLastData, sIrqs;

OSSystemWork *OS_GetSystemWork(void) { return &sSystemWork; }
OSIntrMode OS_DisableInterrupts(void) { return 0; }
OSIntrMode OS_RestoreInterrupts(OSIntrMode mode) { return mode; }
u32 OS_ResetRequestIrqMask(u32 mask) { (void)mask; return 0; }
u32 OS_SetIrqFunction(u32 mask, void (*fn)(void)) { (void)mask; (void)fn; return 0; }
u32 OS_EnableIrqMask(u32 mask) { (void)mask; return 0; }
void NitroPort_RaiseIrq(u32 mask) {
    sIrqs |= mask;
    PXIi_HandlerRecvFifoNotEmpty();
}
void NitroPort_Log(const char *fmt, ...) { (void)fmt; sLogs++; }
static void callback(PXIFifoTag tag, u32 data, BOOL err) {
    sCallbackCalls++; sLastTag = (int)tag; sLastData = data; sLastErr = err;
}

int main(void) {
    PXI_Init();
    PXI_SetFifoRecvCallback(PXI_FIFO_TAG_MIC, callback);
    assert(PXI_SendWordByFifo(PXI_FIFO_TAG_MIC, 0x12345u, FALSE) == PXI_FIFO_SUCCESS);
    assert(sCallbackCalls == 1 && sLastTag == PXI_FIFO_TAG_MIC &&
           sLastData == 0x12345u && sLastErr && (sIrqs & OS_IE_FIFO_RECV));
    assert(NitroPort_WasReported("ARM7 service: microphone"));
    int logs = sLogs;
    for (int i = 0; i < 3; i++) {
        assert(PXI_SendWordByFifo(PXI_FIFO_TAG_MIC, 0x12345u, TRUE) == PXI_FIFO_SUCCESS);
    }
    /* No echo for an already-failing message (SDK PXI_fifo.c:182-189). */
    assert(sCallbackCalls == 1 && sLogs == logs);
    /* Tags above the named range stay inside sTagNames[PXI_MAX_FIFO_TAG]. */
    PXI_SetFifoRecvCallback(31, callback);
    assert(PXI_SendWordByFifo(31, 0x55u, FALSE) == PXI_FIFO_SUCCESS);
    assert(sCallbackCalls == 2 && sLastTag == 31 && sLastData == 0x55u && sLastErr);
    assert(NitroPort_WasReported("ARM7 service: unknown"));
    printf("PASS PXI: per-tag err=TRUE echo, once-log, no ack loop, tag-name table\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-pxi-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(nitro)
        (tmp / "nitro_port.h").write_text(port)
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [COMPAT / "pxi.c", COMPAT / "port_log.c", tmp / "test.c"], "pxi.exe")
        print(run(exe), end="")


def test_pm():
    nitro = common_nitro() + r"""
#define SPI_PXI_START_BIT 0x02000000u
#define SPI_PXI_END_BIT 0x01000000u
#define SPI_PXI_RESULT_COMMAND_SHIFT 8
#define SPI_PXI_RESULT_COMMAND_MASK 0x00007F00u
#define SPI_PXI_RESULT_DATA_MASK 0x000000FFu
#define SPI_PXI_COMMAND_PM_SYNC 0x0060u
#define SPI_PXI_COMMAND_PM_SLEEP_START 0x0061u
#define SPI_PXI_COMMAND_PM_UTILITY 0x0063u
#define SPI_PXI_COMMAND_PM_REG_WRITE 0x0064u
#define SPI_PXI_COMMAND_PM_REG_READ 0x0065u
#define SPI_PXI_COMMAND_PM_SELF_BLINK 0x0066u
#define SPI_PXI_COMMAND_PM_GET_BLINK 0x0067u
#define SPI_PXI_COMMAND_PM_REG0VALUE 0x0070u
#define PM_RESULT_SUCCESS 0u
#define PM_RESULT_ERROR 2u
#define PMIC_REG_NUMS 5
#define REG_PMIC_CTL_ADDR 0
#define REG_PMIC_STAT_ADDR 1
#define PMIC_CTL_SND_PWR 0x01u
#define PMIC_CTL_SND_VOLCTRL 0x02u
#define PMIC_CTL_BKLT1 0x04u
#define PMIC_CTL_BKLT2 0x08u
#define PXI_FIFO_TAG_PM 8
#define PM_UTIL_DUMMY 0
#define PM_UTIL_LED_ON 1
#define PM_UTIL_LED_BLINK_HIGH_SPEED 2
#define PM_UTIL_LED_BLINK_LOW_SPEED 3
#define PM_UTIL_LCD1_BACKLIGHT_ON 4
#define PM_UTIL_LCD1_BACKLIGHT_OFF 5
#define PM_UTIL_LCD2_BACKLIGHT_ON 6
#define PM_UTIL_LCD2_BACKLIGHT_OFF 7
#define PM_UTIL_LCD12_BACKLIGHT_ON 8
#define PM_UTIL_LCD12_BACKLIGHT_OFF 9
#define PM_UTIL_SOUND_POWER_ON 10
#define PM_UTIL_SOUND_POWER_OFF 11
#define PM_UTIL_SOUND_VOL_CTRL_ON 12
#define PM_UTIL_SOUND_VOL_CTRL_OFF 13
#define PM_UTIL_FORCE_POWER_OFF 14
#define PM_UTIL_FORCE_POWER_ON 15
typedef enum { PM_LED_PATTERN_ON = 1 } PMLEDPattern;
#endif
"""
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <nitro.h>
#include <nitro_port.h>

static int sLogLines;
static char sLogText[4096];
static int sReplies;
static u32 sReply;

void NitroPort_Log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(sLogText + strlen(sLogText), sizeof(sLogText) - strlen(sLogText), fmt, args);
    va_end(args);
    strcat(sLogText, "\n");
    sLogLines++;
}
void NitroPort_RaiseIrq(u32 mask) { (void)mask; }
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err) {
    assert(tag == PXI_FIFO_TAG_PM && !err);
    sReplies++; sReply = data;
}
void NitroPort_ResetPmState(void);
void NitroPort_HandlePm(int tag, u32 data, BOOL err);

static u32 command(u32 cmd, u32 first, BOOL two_words, u32 second) {
    int before = sReplies;
    NitroPort_HandlePm(PXI_FIFO_TAG_PM, (cmd << SPI_PXI_RESULT_COMMAND_SHIFT) |
                       (first & 0xffu) | SPI_PXI_START_BIT | (two_words ? 0u : SPI_PXI_END_BIT),
                       FALSE);
    if (two_words) {
        NitroPort_HandlePm(PXI_FIFO_TAG_PM, 0x00010000u | (second & 0xffffu) | SPI_PXI_END_BIT,
                       FALSE);
    }
    assert(sReplies == before + 1);
    return sReply & SPI_PXI_RESULT_DATA_MASK;
}

int main(void) {
    int lines;
    NitroPort_ResetPmState();
    assert(command(SPI_PXI_COMMAND_PM_UTILITY, 0, TRUE, PM_UTIL_LCD1_BACKLIGHT_ON)
           == PM_RESULT_SUCCESS);
    assert(sLogLines == 0);

    /* Unsupported LED and power-off requests return PM_RESULT_ERROR once. */
    assert(command(SPI_PXI_COMMAND_PM_UTILITY, 0, TRUE, PM_UTIL_LED_ON) == PM_RESULT_ERROR);
    lines = sLogLines;
    assert(lines >= 1 && strstr(sLogText, "PM utility: LED") != NULL);
    assert(command(SPI_PXI_COMMAND_PM_UTILITY, 0, TRUE, PM_UTIL_LED_ON) == PM_RESULT_ERROR);
    assert(sLogLines == lines);
    assert(command(SPI_PXI_COMMAND_PM_UTILITY, 0, TRUE, PM_UTIL_FORCE_POWER_OFF)
           == PM_RESULT_ERROR);
    assert(strstr(sLogText, "PM utility: power off") != NULL);
    assert(command(SPI_PXI_COMMAND_PM_UTILITY, 0, TRUE, 99u) == PM_RESULT_ERROR);
    assert(strstr(sLogText, "PM utility: unknown") != NULL);

    /* SYNC is the handshake PMi_SendSleepStart waits on (NitroSDK/src/pm.c:188-189,207). */
    assert(command(SPI_PXI_COMMAND_PM_SYNC, 0u, FALSE, 0) == PM_RESULT_SUCCESS);
    assert(command(SPI_PXI_COMMAND_PM_SLEEP_START, 0u, TRUE, 0x1234u) == PM_RESULT_ERROR);
    assert(strstr(sLogText, "PM sleep start") != NULL);
    printf("PASS PM: documented PM_RESULT_ERROR and once-logs for LED/power-off/sleep\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-pm-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(nitro)
        (tmp / "nitro_port.h").write_text(common_port() + "#endif\n")
        (tmp / "nitro/spi/common").mkdir(parents=True)
        (tmp / "nitro/spi/common/type.h").write_text("/* stub */\n")
        (tmp / "nitro/spi/common/pm_common.h").write_text("/* stub */\n")
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [COMPAT / "port_pm.c", COMPAT / "port_log.c", tmp / "test.c"], "pm.exe")
        print(run(exe), end="")


def test_dma():
    nitro = common_nitro() + r"""
#define PORT_DMA_REGS 12
#define REG_DMA0SAD_ADDR ((u32)(uintptr_t)sDmaRegs)
extern u32 *sDmaRegs;
#define MI_DMA_ENABLE 0x80000000u
#define MI_DMA_CONTINUOUS_ON 0x10000000u
#define MI_DMA_32BIT_BUS 0x00000004u
#define MI_DMA_TIMING_MASK (7u << 27)
#define MI_DMA_TIMING_IMM (0u << 27)
#define MI_DMA_TIMING_GXFIFO (1u << 27)
#define MI_DMA_TIMING_H_BLANK (2u << 27)
#define MI_DMA_TIMING_V_BLANK (3u << 27)
#define MI_DMA_TIMING_DISP (4u << 27)
#define MI_DMA_TIMING_CARD (5u << 27)
#define MI_DMA_TIMING_DISP_MMEM (6u << 27)
#define REG_MI_DMA0CNT_I_MASK 0x40000000u
#define REG_MI_DMA0CNT_WORDCNT_MASK 0x001FFFFFu
#define REG_MI_DMA0CNT_WORDCNT_SHIFT 0
#define REG_MI_DMA0CNT_SAR_MASK 0x00600000u
#define REG_MI_DMA0CNT_SAR_SHIFT 21
#define REG_MI_DMA0CNT_DAR_MASK 0x01800000u
#define REG_MI_DMA0CNT_DAR_SHIFT 23
#define REG_GXFIFO_ADDR 0x04000400u
#define OS_IE_DMA0 (1u << 8)
#define OS_IE_V_BLANK (1u << 3)
#define OS_IE_H_BLANK (1u << 1)
#endif
"""
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <nitro.h>
#include <nitro_port.h>

u32 *sDmaRegs;
static int sLogLines;
static char sLogText[2048];
static u32 sIrqs;

void NitroPort_Log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(sLogText + strlen(sLogText), sizeof(sLogText) - strlen(sLogText), fmt, args);
    va_end(args);
    strcat(sLogText, "\n");
    sLogLines++;
}
void NitroPort_RaiseIrq(u32 mask) { sIrqs |= mask; }
void NitroPort_MemoryWritten(const void *p, unsigned n) { (void)p; (void)n; }
void NitroPort_GxFifoWords(const u32 *p, u32 n) { (void)p; (void)n; }
void NitroPort_GxFifoWord(u32 w) { (void)w; }
void NitroPort_GxRefresh(void) {}
void NitroPort_DmaStart(u32 dmaNo);

static void unsupported(u32 channel, u32 timing, const char *name) {
    u32 *cnt = &sDmaRegs[channel * 3 + 2];
    int before = sLogLines;
    u32 before_irqs = sIrqs;
    *cnt = MI_DMA_ENABLE | REG_MI_DMA0CNT_I_MASK | timing | 4u;
    NitroPort_DmaStart(channel);
    assert((*cnt & MI_DMA_ENABLE) == 0);
    assert(sIrqs == (before_irqs | (OS_IE_DMA0 << channel)));
    assert(sLogLines == before + 1);
    assert(strstr(sLogText, name) != NULL);
    /* A repeat must not log again, and still completes. */
    *cnt = MI_DMA_ENABLE | REG_MI_DMA0CNT_I_MASK | timing | 4u;
    NitroPort_DmaStart(channel);
    assert((*cnt & MI_DMA_ENABLE) == 0);
    assert(sLogLines == before + 1);
}

int main(void) {
    sDmaRegs = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(sDmaRegs != MAP_FAILED);
    unsupported(0, MI_DMA_TIMING_DISP, "DMA timing: display start");
    unsupported(1, MI_DMA_TIMING_DISP_MMEM, "DMA timing: main memory display");
    unsupported(2, MI_DMA_TIMING_CARD, "DMA timing: DS card");
    unsupported(3, 7u << 27, "DMA timing: GBA cartridge");
    printf("PASS DMA: unsupported timings clear busy, raise completion, log once\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-dma-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(nitro)
        (tmp / "nitro_port.h").write_text(common_port() + "#endif\n")
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [COMPAT / "port_dma.c", COMPAT / "port_log.c", tmp / "test.c"], "dma.exe",
                    extra_flags=["-Wno-error=int-to-pointer-cast", "-Wno-error=pointer-to-int-cast"])
        print(run(exe), end="")


def test_rtc():
    nitro = common_nitro() + r"""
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
#define PXI_FIFO_TAG_RTC 5
typedef struct { u8 year, month, day, week; } RTCRawDate;
typedef struct { u8 hour, afternoon, minute, second; } RTCRawTime;
typedef union RTCRawData {
    struct { RTCRawDate date; RTCRawTime time; } t;
    u32 words[2];
} RTCRawData;
typedef struct { u32 real_time_clock[4]; } OSSystemWork;
OSSystemWork *OS_GetSystemWork(void);
#endif
"""
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <nitro.h>
#include <nitro_port.h>

static OSSystemWork sWork;
static int sLogLines;
static char sLogText[1024];
static u32 sReply;
static int sReplies;

OSSystemWork *OS_GetSystemWork(void) { return &sWork; }
void NitroPort_Log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(sLogText + strlen(sLogText), sizeof(sLogText) - strlen(sLogText), fmt, args);
    va_end(args);
    strcat(sLogText, "\n");
    sLogLines++;
}
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err) {
    assert(tag == PXI_FIFO_TAG_RTC && !err);
    sReplies++; sReply = data;
}
void NitroPort_HandleRtc(int tag, u32 data, BOOL err);

static u32 send(u32 cmd) {
    int before = sReplies;
    NitroPort_HandleRtc(PXI_FIFO_TAG_RTC, cmd << RTC_PXI_COMMAND_SHIFT, FALSE);
    assert(sReplies == before + 1);
    return sReply & 0xffu;
}

int main(void) {
    int lines;
    assert(send(RTC_PXI_COMMAND_RESET) == RTC_PXI_RESULT_INVALID_COMMAND);
    lines = sLogLines;
    assert(lines >= 1 && strstr(sLogText, "RTC reset") != NULL);
    assert(send(RTC_PXI_COMMAND_RESET) == RTC_PXI_RESULT_INVALID_COMMAND);
    assert(sLogLines == lines);
    assert(send(RTC_PXI_COMMAND_SET_HOUR_FORMAT) == RTC_PXI_RESULT_INVALID_COMMAND);
    assert(strstr(sLogText, "RTC set hour format") != NULL);
    assert(send(RTC_PXI_COMMAND_READ_DATE) == RTC_PXI_RESULT_SUCCESS);
    assert(sLogLines == lines + 1);
    printf("PASS RTC: no-op commands return INVALID_COMMAND and log once\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-rtc-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(nitro)
        (tmp / "nitro_port.h").write_text(common_port() + "#endif\n")
        (tmp / "nitro/rtc/common").mkdir(parents=True)
        (tmp / "nitro/rtc/common/fifo.h").write_text("/* stub */\n")
        (tmp / "nitro/rtc/common/type.h").write_text("/* stub */\n")
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [COMPAT / "port_rtc.c", COMPAT / "port_log.c", tmp / "test.c"], "rtc.exe")
        print(run(exe), end="")


def test_card():
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <nitro.h>
#include <nitro_port.h>
#include "card_common.h"

static int sLogLines;
static char sLogText[1024];

void NitroPort_Log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(sLogText + strlen(sLogText), sizeof(sLogText) - strlen(sLogText), fmt, args);
    va_end(args);
    strcat(sLogText, "\n");
    sLogLines++;
}
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err) { (void)tag; (void)data; (void)err; }
uint64_t NitroPortPlatform_Nanoseconds(void) { return 0; }
void NitroPortPlatform_Sleep(uint32_t microseconds) { (void)microseconds; }
int NitroPort_Cheat(int cheat) { (void)cheat; return 0; }
CardCommon cardi_common;
extern void NitroPort_HandleCard(int tag, u32 data, BOOL err);

static u32 request(CARDRequest req) {
    CARDiCommandArg cmd = { CARD_BACKUP_TYPE_FLASH_4MBITS, 0, 0, 0, CARD_RESULT_NO_RESPONSE };
    cardi_common.cmd = &cmd;
    /* CARD_REQ_INIT then the shared-memory address (err=TRUE). */
    NitroPort_HandleCard(PXI_FIFO_TAG_FS, (u32)CARD_REQ_INIT, TRUE);
    NitroPort_HandleCard(PXI_FIFO_TAG_FS, (u32)(uintptr_t)&cmd, TRUE);
    assert(cmd.result == CARD_RESULT_SUCCESS);
    NitroPort_HandleCard(PXI_FIFO_TAG_FS, (u32)req, TRUE);
    return (u32)cmd.result;
}

int main(int argc, char **argv) {
    int lines;
    assert(argc == 2 && NitroPort_SetSavePath(argv[1]));
    assert(request((CARDRequest)99) == CARD_RESULT_UNSUPPORTED);
    lines = sLogLines;
    assert(lines >= 1 && strstr(sLogText, "CARD command: unsupported") != NULL);
    assert(request((CARDRequest)99) == CARD_RESULT_UNSUPPORTED);
    assert(sLogLines == lines);
    printf("PASS CARD: unsupported command returns CARD_RESULT_UNSUPPORTED and logs once\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-card-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(p2.NITRO_H)
        (tmp / "nitro_port.h").write_text(p2.NITRO_PORT_H)
        (tmp / "card_common.h").write_text(p2.CARD_COMMON_H)
        (tmp / "test.c").write_text(main)
        exe = p2.build(tmp, [COMPAT / "port_card.c", COMPAT / "port_save_backup.c",
                             COMPAT / "port_save_import.c", tmp / "test.c"], "card.exe")
        print(run(exe, [str(tmp / "card-save.sav")]), end="")


def test_overlay():
    nitro = common_nitro() + r"""
#define HW_ITCM 0x00000000u
#define HW_DTCM 0x02000000u
#define MI_PROCESSOR_ARM9 0
typedef u32 MIProcessor;
typedef u32 FSOverlayID;
typedef struct FSOverlayInfoHeader {
    u32 id;
    u8 *ram_address;
    u32 ram_size, bss_size, file_id;
    void (**sinit_init)(void);
    void (**sinit_init_end)(void);
} FSOverlayInfoHeader;
typedef struct FSOverlayInfo {
    FSOverlayInfoHeader header;
    MIProcessor target;
} FSOverlayInfo;
#endif
"""
    port = common_port() + r"""
enum { NITRO_PORT_OVERLAY_MAIN = 0, NITRO_PORT_OVERLAY_ITCM = 1, NITRO_PORT_OVERLAY_DTCM = 2 };
typedef struct NitroPortOverlay {
    const char *name;
    u32 region;
    u8 *dataStart;
    u8 *dataEnd;
    u8 *bssStart;
    u8 *bssEnd;
    void (**sinitStart)(void);
    void (**sinitEnd)(void);
} NitroPortOverlay;
void NitroPort_SetOverlays(const NitroPortOverlay *overlays, u32 count);
u32 NitroPort_OverlayCount(void);
BOOL NitroPort_IsOverlayLoaded(u32 id);
BOOL NitroPort_OverlayInfo(FSOverlayInfo *p_ovi, MIProcessor target, FSOverlayID id);
BOOL NitroPort_OverlayLoadImage(const FSOverlayInfo *p_ovi);
uint32_t NitroPort_OverlaySerial(void);
void NitroPort_MemoryWritten(const void *p, unsigned n);
extern int sFailCallocAt, sFailMallocAt, sAllocCalls, sLiveAllocs, sLogLines;
#endif
"""
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <nitro.h>
#include <nitro_port.h>

int sFailCallocAt = 0, sFailMallocAt = 0, sAllocCalls = 0, sLiveAllocs = 0, sLogLines = 0;
void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void __real_free(void *p);
void *__wrap_malloc(size_t size) {
    sAllocCalls++;
    if (sFailMallocAt && sAllocCalls == sFailMallocAt) { return NULL; }
    void *p = __real_malloc(size);
    if (p != NULL) { sLiveAllocs++; }
    return p;
}
void *__wrap_calloc(size_t n, size_t size) {
    sAllocCalls++;
    if (sFailCallocAt && sAllocCalls == sFailCallocAt) { return NULL; }
    void *p = __real_calloc(n, size);
    if (p != NULL) { sLiveAllocs++; }
    return p;
}
void __wrap_free(void *p) {
    if (p != NULL) { sLiveAllocs--; }
    __real_free(p);
}
void NitroPort_Log(const char *fmt, ...) { (void)fmt; sLogLines++; }
void NitroPort_MemoryWritten(const void *p, unsigned n) { (void)p; (void)n; }

static u8 data0[64], data1[64], bss0[64], bss1[64];
static const NitroPortOverlay overlays[2] = {
    { "ov0", 0, data0, data0 + sizeof(data0), bss0, bss0 + sizeof(bss0), NULL, NULL },
    { "ov1", 0, data1, data1 + sizeof(data1), bss1, bss1 + sizeof(bss1), NULL, NULL },
};

static void check_failed_state(void) {
    FSOverlayInfo info;
    assert(NitroPort_OverlayCount() == 0);
    assert(!NitroPort_IsOverlayLoaded(0));
    assert(!NitroPort_OverlayInfo(&info, MI_PROCESSOR_ARM9, 0));
    assert(!NitroPort_OverlayLoadImage(&info));
    assert(sLiveAllocs == 0);
    assert(sLogLines == 1);
}

int main(void) {
    FSOverlayInfo info;
    sAllocCalls = 0; sLiveAllocs = 0; sLogLines = 0;
    NitroPort_SetOverlays(overlays, 2);
    assert(NitroPort_OverlayCount() == 2);
    assert(NitroPort_OverlayInfo(&info, MI_PROCESSOR_ARM9, 1));
    assert(NitroPort_OverlayLoadImage(&info));
    assert(NitroPort_IsOverlayLoaded(1));
    NitroPort_SetOverlays(NULL, 0);
    assert(sLiveAllocs == 0);

    sAllocCalls = 0; sLiveAllocs = 0; sLogLines = 0; sFailCallocAt = 1; sFailMallocAt = 0;
    NitroPort_SetOverlays(overlays, 2);
    check_failed_state();

    sAllocCalls = 0; sLiveAllocs = 0; sLogLines = 0; sFailCallocAt = 0; sFailMallocAt = 4;
    NitroPort_SetOverlays(overlays, 2);
    check_failed_state();

    printf("PASS overlay: allocation failure propagates as overlay failure, no abort\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-overlay-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(nitro)
        (tmp / "nitro_port.h").write_text(port)
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [COMPAT / "port_overlay.c", COMPAT / "port_log.c",
                            tmp / "test.c"], "overlay.exe",
                    extra_flags=["-Wl,--wrap=malloc,--wrap=calloc,--wrap=free"])
        print(run(exe), end="")


def test_stub_logs():
    main = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <nitro.h>
#include <nitro_port.h>

extern int NitroPort_Unimplemented(const char *what);
void NitroPort_Log(const char *fmt, ...) {
    va_list args;
    (void)args;
    (void)fmt;
}
extern int MB_Init(void *work, void *user, u32 ggid, u32 tgid, u32 dmaNo);
extern void MB_End(void);
extern u32 MB_GetSegmentLength(void *file);
extern u32 DSProt_DetectFlashcart(void *callback);
extern u32 DSProt_DetectNotFlashcart(void *callback);
extern int WM_ReadStatus(void *status);
extern int WM_SetPortCallback(u16 port, void *cb, void *arg);

static int sCalls;
static void pass_callback(void) { sCalls++; }

int main(void) {
    assert(MB_Init(NULL, NULL, 0, 0, 0) != 0);
    assert(NitroPort_WasReported("MB_Init"));
    assert(MB_Init(NULL, NULL, 0, 0, 0) != 0);
    MB_End();
    assert(NitroPort_WasReported("MB_End"));
    assert(MB_GetSegmentLength(NULL) == 0);
    assert(NitroPort_WasReported("MB_GetSegmentLength"));

    assert(DSProt_DetectFlashcart(pass_callback) == 0 && sCalls == 0);
    assert(NitroPort_WasReported("DSProt_DetectFlashcart"));
    assert(DSProt_DetectNotFlashcart(pass_callback) == 1 && sCalls == 1);
    assert(NitroPort_WasReported("DSProt_DetectNotFlashcart"));
    assert(DSProt_DetectNotFlashcart(pass_callback) == 1 && sCalls == 2);

    assert(WM_ReadStatus(NULL) == 4); /* WM_ERRCODE_WM_DISABLE */
    assert(NitroPort_WasReported("WM_ReadStatus"));
    assert(WM_SetPortCallback(0, NULL, NULL) == 0); /* required by wireless_manager.c:1074 */
    assert(NitroPort_WasReported("WM_SetPortCallback"));
    printf("PASS stubs: MB/DSProt/WM log once and return documented values\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="p7-stubs-", dir=str(SCRATCH)) as t:
        tmp = Path(t)
        (tmp / "nitro.h").write_text(common_nitro() + "#endif\n")
        (tmp / "nitro_port.h").write_text(common_port() + "#endif\n")
        (tmp / "test.c").write_text(main)
        exe = build(tmp, [STUBS / "mb_stubs.c", STUBS / "dsprot_stubs.c",
                          STUBS / "wm_stubs.c", COMPAT / "port_log.c", tmp / "test.c"],
                    "stubs.exe")
        print(run(exe), end="")


def main():
    SCRATCH.mkdir(parents=True, exist_ok=True)
    cases = [("pxi", test_pxi), ("pm", test_pm), ("dma", test_dma),
             ("rtc", test_rtc), ("card", test_card), ("overlay", test_overlay),
             ("stubs", test_stub_logs)]
    selected = set(sys.argv[1:]) if len(sys.argv) > 1 else None
    for name, fn in cases:
        if selected is None or name in selected:
            print(f"== {name} ==", flush=True)
            fn()
    print("PASS P7 compatibility honesty: all cases", flush=True)


if __name__ == "__main__":
    main()
