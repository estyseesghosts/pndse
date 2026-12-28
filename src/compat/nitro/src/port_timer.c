/*
 * The DS's four hardware timers, and the V-count, driven by a real clock.
 *
 * Each DS timer is a 16-bit counter that counts up at the bus clock
 * (33,513,982 Hz) divided by 1, 64, 256 or 1024, reloads a set value when
 * it overflows, and can request an interrupt then (or make the next timer
 * count one up: "cascade"). NitroSDK's tick (OS_GetTick: timer 0), alarms
 * (timer 1) and the game's play-time clock (timer 3) are all built on them.
 *
 * The port can't see reads of the counter registers, so it brings the
 * counters up to date ("syncs") at the moments that matter: when the SDK
 * writes a timer (the patched OS_SetTimerCount/OS_SetTimerControl call
 * NitroPort_TimerSetReload/NitroPort_TimerSetControl), when it reads the
 * tick (the patched OS_GetTick calls NitroPort_SyncTimers), and every frame.
 * Between syncs a counter reads its last value; with a sync at least every
 * frame that's within 1/60 s.
 *
 * Overflow interrupts are never lost: if a timer would overflow again while
 * the interrupt for its previous overflow is still waiting to be taken, it
 * stops just short and counts the rest at the next sync (the 64-bit tick is
 * the counter plus the number of those interrupts). That only happens if
 * the game keeps interrupts off for longer than an overflow period (125 ms
 * at the tick's speed), or the program was suspended.
 */

#include <nitro.h>
#include <nitro_port.h>

#include "port_platform.h"

/* libctru's tick counter, for the timer-sync cost. Not included as a header:
 * its types clash with the SDK's (port_render2d.c does the same). Host builds
 * have no counter, so the cost reads 0. */
#ifdef __3DS__
extern u64 svcGetSystemTick(void);
#define PORT_NOW() svcGetSystemTick()
#else
#define PORT_NOW() 0
#endif

#define DS_BUS_HZ 33513982ULL
#define CYCLES_PER_LINE 2130ULL /* 355 dots of 6 cycles */
#define LINES_PER_FRAME 263

#define TMCNT_PRESCALER 0x0003
#define TMCNT_CASCADE 0x0004
#define TMCNT_IRQ 0x0040
#define TMCNT_ENABLE 0x0080

#define REG_COUNT(i) (*(REGType16v *)((u32)REG_TM0CNT_L_ADDR + (u32)(i) * 4))
#define REG_CONTROL(i) (*(REGType16v *)((u32)REG_TM0CNT_H_ADDR + (u32)(i) * 4))

typedef struct {
    u16 reload;
    u16 control;
    u32 counter;
    u64 last; /* clock (in bus cycles) the counter is up to date with */
} Timer;

/* Exact reciprocal divisors for the timer sync. ARM11 has no hardware
 * divide: the old table of prescalers and CYCLES_PER_LINE cost up to five
 * __aeabi_uldivmod calls per NitroPort_SyncTimers. The prescalers are powers
 * of two (exact shifts); the V-count line count uses a 32-bit magic
 * reciprocal with a bounded exact remainder correction. */
static const u32 sPrescaleShift[4] = {0u, 6u, 8u, 10u};
#define LINE_MAGIC 2016426ULL /* ceil(2^32 / 2130) */

static u32 div_line32(u32 x) {
    u32 q = (u32)(((u64)x * LINE_MAGIC) >> 32);
    s32 r = (s32)(x - q * (u32)CYCLES_PER_LINE);

    while (r < 0) {
        --q;
        r += (s32)CYCLES_PER_LINE;
    }
    while (r >= (s32)CYCLES_PER_LINE) {
        ++q;
        r -= (s32)CYCLES_PER_LINE;
    }
    return q;
}

static u64 div_line(u64 n) {
    const u32 hi = (u32)(n >> 32);
    const u32 lo = (u32)n;
    const u32 qh = div_line32(hi);
    const u32 rh = hi - qh * (u32)CYCLES_PER_LINE;
    const u64 rem = ((u64)rh << 32) | lo;
    /* rem < CYCLES_PER_LINE * 2^32; halving keeps the multiply below 2^64. */
    u64 ql = ((rem >> 1) * LINE_MAGIC) >> 31;
    s64 r = (s64)rem - (s64)ql * (s64)CYCLES_PER_LINE;

    while (r < 0) {
        --ql;
        r += (s64)CYCLES_PER_LINE;
    }
    while (r >= (s64)CYCLES_PER_LINE) {
        ++ql;
        r -= (s64)CYCLES_PER_LINE;
    }
    return ((u64)qh << 32) + ql;
}

static Timer sTimers[4];
static u64 (*sClockSource)(void);
static BOOL sClockStarted;
static u64 sClockStart;
static u64 sClockOffset; /* bus cycles removed from the clock across suspend */
static u64 sClockLast;   /* adjusted cycles at the last timer sync */
static BOOL sVBlankSeen;
static u64 sVBlankStart;
static u64 sSyncCalls, sSyncTicks;
static u64 sSoundPumpTicks;
static u32 sSoundPumpCalls;

/* ------------------------------------------------------------------ clock */

static u64 raw_cycles(void) {
    u64 ns;

    if (sClockSource != NULL) {
        return sClockSource();
    }
    if (!sClockStarted) {
        sClockStarted = TRUE;
        sClockStart = NitroPortPlatform_Nanoseconds();
    }
    ns = NitroPortPlatform_Nanoseconds() - sClockStart;
    return (ns / 1000000000ULL) * DS_BUS_HZ + (ns % 1000000000ULL) * DS_BUS_HZ / 1000000000ULL;
}

u64 NitroPort_Cycles(void) {
    const u64 raw = raw_cycles();
    return raw >= sClockOffset ? raw - sClockOffset : 0;
}

/* Rebase the DS timer clock after HOME/sleep. aptMainLoop blocks the game
 * thread without calling NitroPort_SyncTimers, while the wall clock
 * (svcGetSystemTick on 3DS) keeps counting. sClockLast is the adjusted clock
 * at the last sync before suspension; shifting the epoch by the gap lets the
 * timers and V-count continue from there instead of jumping OS_GetTick and
 * alarms by the whole HOME/sleep interval. */
void NitroPort_TimerClockRestore(void) {
    const u64 now = NitroPort_Cycles();

    if (now > sClockLast) {
        sClockOffset += now - sClockLast;
    }
}

void NitroPort_SetClockSource(u64 (*source)(void)) {
    int i;
    u64 now;

    sClockSource = source;
    /* Counting continues from the new clock's "now". */
    now = NitroPort_Cycles();
    sClockLast = now;
    for (i = 0; i < 4; i++) {
        sTimers[i].last = now;
    }
}

/* ----------------------------------------------------------------- timers */

/* Count `counts` more on timer i. Returns how many were counted (fewer if
 * it stopped short of an overflow whose interrupt is still pending). */
static u64 Count(int i, u64 counts) {
    Timer *t = &sTimers[i];
    u32 irq = (u32)OS_IE_TIMER0 << i;
    BOOL wantsIrq = (t->control & TMCNT_IRQ) && (reg_OS_IE & irq);
    u64 used = 0;

    while (counts > 0) {
        u32 toOverflow = 0x10000 - t->counter;

        if (counts < toOverflow) {
            t->counter += (u32)counts;
            used += counts;
            break;
        }
        if (wantsIrq && (reg_OS_IF & irq)) {
            /* The last overflow hasn't been handled: wait just before the
             * next one. */
            t->counter += toOverflow - 1;
            used += toOverflow - 1;
            break;
        }
        counts -= toOverflow;
        used += toOverflow;
        t->counter = t->reload;
        if (t->control & TMCNT_IRQ) {
            reg_OS_IF |= irq;
        }
        if (i < 3 && (sTimers[i + 1].control & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                         (TMCNT_ENABLE | TMCNT_CASCADE)) {
            (void)Count(i + 1, 1);
        }
        if (!wantsIrq && counts > 0) {
            /* Nobody counts these interrupts: skip whole periods at once. */
            u64 period = 0x10000 - t->reload;
            u64 whole = counts / period;

            if (whole > 0 && i < 3 &&
                (sTimers[i + 1].control & (TMCNT_ENABLE | TMCNT_CASCADE)) ==
                    (TMCNT_ENABLE | TMCNT_CASCADE)) {
                (void)Count(i + 1, whole);
            }
            counts -= whole * period;
            used += whole * period;
        }
    }
    REG_COUNT(i) = (u16)t->counter;
    return used;
}

static void Advance(int i, u64 now) {
    Timer *t = &sTimers[i];
    u32 shift;
    u64 counts;

    if (!(t->control & TMCNT_ENABLE) || (t->control & TMCNT_CASCADE) || now <= t->last) {
        return;
    }
    shift = sPrescaleShift[t->control & TMCNT_PRESCALER];
    counts = (now - t->last) >> shift;
    if (counts > 0) {
        t->last += Count(i, counts) << shift;
    }
}

void NitroPort_SyncTimers(void) {
    u64 now = NitroPort_Cycles();

    sClockLast = now;
#ifndef HGSS_PROFILE_OFF
    u64 t0 = PORT_NOW();
#endif
    int i;

    for (i = 0; i < 4; i++) {
        Advance(i, now);
    }
    if (sVBlankSeen) {
        u64 line = div_line(now - sVBlankStart);

        reg_GX_VCOUNT = (u16)((192 + line) % LINES_PER_FRAME);
    }
#ifndef HGSS_PROFILE_OFF
    sSyncTicks += PORT_NOW() - t0;
    sSyncCalls++;
#endif
}

/* The syncs so far and their cost, in ARM11 ticks (NitroPort_SyncTimers).
 * OS_GetTick is the hot caller; the V-blank and timer writes sync too. */
void NitroPort_SyncTimersStats(u64 *calls, u64 *ticks) {
    *calls = sSyncCalls;
    *ticks = sSyncTicks;
}

/* ------------------------------------------------------- sound-pump time */

/* The main program reports how long a NitroPort_SoundPumpReplies call took
 * (the API is here because this file owns the tick counters; the call site
 * is hgss/game/app/main_3ds.c). */
void NitroPort_NoteSoundPumpTicks(u64 ticks) {
    sSoundPumpTicks += ticks;
    sSoundPumpCalls++;
}

void NitroPort_SoundPumpTickStats(u64 *ticks, u32 *calls) {
    *ticks = sSoundPumpTicks;
    *calls = sSoundPumpCalls;
}

void NitroPort_TimerSetReload(int id, u16 count) {
    if (id < 0 || id > 3) {
        return;
    }
    NitroPort_SyncTimers();
    /* Writing TMxCNT_L sets the reload value; reading it gives the count. */
    sTimers[id].reload = count;
}

void NitroPort_TimerSetControl(int id, u16 control) {
    Timer *t;
    u16 old;

    if (id < 0 || id > 3) {
        return;
    }
    NitroPort_SyncTimers();
    t = &sTimers[id];
    old = t->control;
    t->control = control;
    REG_CONTROL(id) = control;
    if (!(old & TMCNT_ENABLE) && (control & TMCNT_ENABLE)) {
        /* Starting: the counter takes the reload value. */
        t->counter = t->reload;
        t->last = NitroPort_Cycles();
        REG_COUNT(id) = (u16)t->counter;
    }
}

/* ---------------------------------------------------------------- V-blank */

void NitroPort_VBlankStarts(void) {
    sVBlankSeen = TRUE;
    sVBlankStart = NitroPort_Cycles();
    NitroPort_SyncTimers();
    reg_GX_VCOUNT = 192;
}
