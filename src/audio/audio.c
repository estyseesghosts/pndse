/*
 * audio.c: DS sound output through NDSP, with a silent fallback.
 *
 * The compat layer runs the original ARM7 sequencer and the DS sound chip
 * model; NitroPort_SoundRender mixes 32768 Hz stereo and is safe to call
 * from another thread (it takes its own lock; alarm replies are pumped on
 * the game thread). A dedicated audio thread on the application core, at a
 * higher priority than the game, refills NDSP wave buffers when the DSP
 * signals a finished frame, so audio never waits on the GPU or on loads.
 * Core 1 is not used: it is shared with the system modules that serve the GPU,
 * the DSP and file reads. A worker belongs there only once an
 * A/B run on the console shows that it helps and does not slow those down.
 * When NDSP cannot start, a silent thread clocks the same sound chip at the
 * same rate and drops the PCM, so game waits on sound cannot stall; if even
 * that thread cannot start, kj_audio_service clocks it from the game thread.
 * Both threads share one atomic stop flag and one shutdown path.
 */

#include "audio/audio.h"

#include "diagnostics/log.h"

#include <3ds.h>
#include <stdint.h>
#include <string.h>

void NitroPort_SoundRender(int16_t *stereo, size_t frames);
void NitroPort_SoundSetInterpolation(int enabled);

/* Held samples, as the DS plays them, unless the build asks for linear
 * interpolation (--define KJ_SND_INTERPOLATE; see port_snd.c). */
#ifdef KJ_SND_INTERPOLATE
#define SOUND_INTERPOLATE 1
#else
#define SOUND_INTERPOLATE 0
#endif

#define SAMPLE_RATE 32768.0f
#define BUFFER_FRAMES 512u /* 15.6 ms per wave buffer */
#define BUFFER_COUNT 4u
#define BUFFER_BYTES (BUFFER_FRAMES * 4u)
/* One NDSP sound frame (coffeepot ctr/engineering/audio.md, The model): the
 * shortest silent gap the DSP can leave when its queue drains. */
#define UNDERRUN_PAD_FRAMES 160u

static ndspWaveBuf s_wave[BUFFER_COUNT];
static int16_t *s_data;
static Thread s_thread;
static Thread s_silent_thread;
static LightEvent s_event;
/* Stop flag shared by the audio thread and the silent clock thread: a defined
 * atomic publication, not volatile. For the audio thread the event carries the
 * wakeup; the release/acquire pair makes the shutdown intent visible to both
 * threads without relying on volatile semantics. */
static bool s_running;
static bool s_ready;
/* Park intent published by the game thread; the worker acknowledgements
 * let kj_audio_park() return only once no thread is mid-render. */
static bool s_parked;
static bool s_park_ack;
static bool s_silent_park_ack;
/* Wake-ups that found every buffer played: the DSP had nothing left to
 * play. Not counted before the first buffers are queued (the old counter
 * reported that start-up wake-up as an underrun in every log). */
static uint32_t s_underruns;
static bool s_primed;
/* Last sample handed to the DSP and the remaining underrun hold. When the
 * queue drains, NDSP outputs hard silence until the next refill; hold the
 * last sample across the start of that refill instead of popping from
 * silence straight into a new waveform (coffeepot
 * ctr/engineering/audio.md, Lessons from ported games: melonDS Switch
 * repeats the last frame on starvation). */
static int16_t s_last_left;
static int16_t s_last_right;
static uint32_t s_pad_frames;

#ifndef HGSS_PROFILE_OFF
/*
 * Profile builds: the refill deadline (coffeepot ctr/engineering/audio.md,
 * "Mixing deadlines": log the time from refill needed to buffer queued, the
 * queue's low-water mark and the DSP's dropped frames) and, where the kernel
 * allows it, the ARM11 performance counters around the mixer
 * (ctr/engineering/cpu-optimization.md, "Hardware performance counters":
 * they work from a .3dsx under Luma3DS on an Old 3DS; they count the whole
 * core, so they are read around the render call on this thread only).
 */
#define REPORT_FILLS 600u
static uint32_t s_fills;
static uint32_t s_wakes;
static uint32_t s_low_water_frames;
static uint64_t s_refill_ticks;
static uint64_t s_refill_max;
static uint64_t s_render_ticks;
static uint64_t s_render_max;
static uint64_t s_flush_ticks;
static uint64_t s_flush_max;
static uint32_t s_dropped_base;
static bool s_pmu;
/* Atomic u64 totals: one writer (the audio thread) via __atomic_fetch_add_n,
 * one reader (perf.c on the main thread) via kj_audio_pmu_totals. */
static uint64_t s_pmu_cycles;
static uint64_t s_pmu_icache_miss;
static uint64_t s_pmu_dcache_read_miss;

#define PMU_REGS                                                                                   \
    (BIT(PERFCOUNTERREG_CORE_COUNT_REG_0) | BIT(PERFCOUNTERREG_CORE_COUNT_REG_1) |                 \
     BIT(PERFCOUNTERREG_CORE_CYCLE_COUNTER))

static void pmu_begin(void) {
#ifdef KJ_PMU_STALL
    /* Profiling variant: reg 1 counts fetch stalls, so audio leaves the
     * counters to the main thread. [sndpmu] lines are absent by design. */
    return;
#else
    u64 unused;

    if (R_FAILED(svcControlPerformanceCounter(&unused, PERFCOUNTEROP_ENABLE, 0, 0))) {
        kj_log("[sndout] ARM11 performance counters unavailable");
        return;
    }
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_VIRTUAL_COUNTER_ENABLED, true, 0);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_0,
                                 PERFCOUNTEREVT_CORE_INST_CACHE_MISS);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_1,
                                 PERFCOUNTEREVT_CORE_DATA_CACHE_READ_MISS);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_SET_EVENT,
                                 PERFCOUNTERREG_CORE_CYCLE_COUNTER,
                                 PERFCOUNTEREVT_CORE_CYCLE_COUNT);
    svcControlPerformanceCounter(&unused, PERFCOUNTEROP_RESET, PMU_REGS, PMU_REGS);
    s_pmu = true;
#endif
}

static void pmu_read(u64 *cycles, u64 *icache, u64 *dcache) {
    svcControlPerformanceCounter(cycles, PERFCOUNTEROP_GET_VALUE, PERFCOUNTERREG_CORE_CYCLE_COUNTER,
                                 0);
    svcControlPerformanceCounter(icache, PERFCOUNTEROP_GET_VALUE, PERFCOUNTERREG_CORE_COUNT_REG_0,
                                 0);
    svcControlPerformanceCounter(dcache, PERFCOUNTEROP_GET_VALUE, PERFCOUNTERREG_CORE_COUNT_REG_1,
                                 0);
}

static void pmu_end(void) {
    u64 unused;

    if (s_pmu) {
        svcControlPerformanceCounter(&unused, PERFCOUNTEROP_DISABLE, 0, 0);
        s_pmu = false;
    }
}

/* Cumulative PMU totals of the mixer windows, for perf.c's window-aligned
 * subtraction. One owner: the audio thread adds each render's delta with an
 * atomic 64-bit fetch-add; the main thread reads with an atomic acquire load
 * in kj_audio_pmu_totals and [sndpmu]. On ARM11 (32-bit) a plain u64
 * read/write pair can tear between the two threads, so double-read retries
 * were not a guarantee. Zeros when the counters are unavailable (or in the
 * fetch-stall variant, where audio leaves the counters to the main thread). */
void kj_audio_pmu_totals(uint64_t *cycles, uint64_t *icache, uint64_t *dcache) {
    *cycles = __atomic_load_n(&s_pmu_cycles, __ATOMIC_ACQUIRE);
    *icache = __atomic_load_n(&s_pmu_icache_miss, __ATOMIC_ACQUIRE);
    *dcache = __atomic_load_n(&s_pmu_dcache_read_miss, __ATOMIC_ACQUIRE);
}

/* Frames still to play: queued buffers, less what the DSP has played of the
 * one it is on. */
static uint32_t queued_frames(void) {
    uint32_t frames = 0;

    for (unsigned i = 0; i < BUFFER_COUNT; ++i) {
        if (s_wave[i].status == NDSP_WBUF_QUEUED || s_wave[i].status == NDSP_WBUF_PLAYING) {
            frames += BUFFER_FRAMES;
        }
    }
    if (frames != 0) {
        const uint32_t played = ndspChnGetSamplePos(0);

        frames -= played < frames ? played : frames;
    }
    return frames;
}

static void report(void) {
    const uint32_t dropped = ndspGetDroppedFrames();

    kj_log("[sndout] fills %lu wakes %lu underruns %lu low_water_frames %lu dsp_dropped %lu "
           "refill_us avg %llu max %llu render_us avg %llu max %llu flush_us avg %llu max %llu",
           (unsigned long)s_fills, (unsigned long)s_wakes, (unsigned long)s_underruns,
           (unsigned long)s_low_water_frames, (unsigned long)(dropped - s_dropped_base),
           (unsigned long long)(s_refill_ticks / (s_wakes ? s_wakes : 1u) / 268u),
           (unsigned long long)(s_refill_max / 268u),
           (unsigned long long)(s_render_ticks / (s_fills ? s_fills : 1u) / 268u),
           (unsigned long long)(s_render_max / 268u),
           (unsigned long long)(s_flush_ticks / (s_fills ? s_fills : 1u) / 268u),
           (unsigned long long)(s_flush_max / 268u));
    if (s_pmu) {
        kj_log("[sndpmu] mixer cycles %llu icache_miss %llu dcache_read_miss %llu",
               (unsigned long long)__atomic_load_n(&s_pmu_cycles, __ATOMIC_ACQUIRE),
               (unsigned long long)__atomic_load_n(&s_pmu_icache_miss, __ATOMIC_ACQUIRE),
               (unsigned long long)__atomic_load_n(&s_pmu_dcache_read_miss,
                                                   __ATOMIC_ACQUIRE));
    }
    /* Per-window figures restart; the PMU totals stay cumulative, as
     * [sndprof]'s mixer ticks are. */
    s_low_water_frames = UINT32_MAX;
    s_refill_max = 0;
    s_render_max = 0;
    s_flush_max = 0;
}
#endif

/*
 * Make a filled wave buffer visible to the DSP. The kernel call cleans the
 * lines itself; DSP_FlushDataCache is an IPC request to the dsp system
 * module. coffeepot ctr/engineering/memory-and-cache.md (Old 3DS,
 * measured): svcFlushProcessDataCache ~22 us for 1 KiB against ~58 us for
 * the IPC flush of the same range, and a reported 1-5 ms for
 * DSP_FlushDataCache when core 1 is busy. Buffers are 2 KiB, 32-byte
 * aligned (linearAlloc) and not touched again until NDSP_WBUF_DONE.
 * --define KJ_SND_DSP_FLUSH_IPC restores the IPC flush for an A/B.
 */
static void flush_for_dsp(int16_t *pcm) {
#ifndef HGSS_PROFILE_OFF
    const u64 start = svcGetSystemTick();
#endif
#ifdef KJ_SND_DSP_FLUSH_IPC
    DSP_FlushDataCache(pcm, BUFFER_BYTES);
#else
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)pcm, BUFFER_BYTES);
#endif
#ifndef HGSS_PROFILE_OFF
    {
        const u64 ticks = svcGetSystemTick() - start;

        s_flush_ticks += ticks;
        if (ticks > s_flush_max) {
            s_flush_max = ticks;
        }
    }
#endif
}

/* Runs on libctru's ndsp thread once per sound frame (about 4.89 ms), while
 * a wave buffer lasts 15.6 ms. Signal only when a buffer is refillable, so the
 * worker wakes for a fill rather than on every sound frame; a buffer marked
 * DONE after the DSP update is seen by the next frame's callback. */
static void ndsp_frame_callback(void *arg) {
    (void)arg;
    for (unsigned i = 0; i < BUFFER_COUNT; ++i) {
        const uint8_t status = s_wave[i].status;

        if (status == NDSP_WBUF_FREE || status == NDSP_WBUF_DONE) {
            LightEvent_Signal(&s_event);
            return;
        }
    }
}

static void fill(ndspWaveBuf *wb) {
#ifndef HGSS_PROFILE_OFF
    u64 c0 = 0, i0 = 0, d0 = 0;
    const u64 start = svcGetSystemTick();

    if (s_pmu) {
        pmu_read(&c0, &i0, &d0);
    }
#endif
    NitroPort_SoundRender(wb->data_pcm16, BUFFER_FRAMES);
    if (s_pad_frames != 0u) {
        const uint32_t pad = s_pad_frames < BUFFER_FRAMES ? s_pad_frames : BUFFER_FRAMES;

        for (uint32_t i = 0u; i < pad; ++i) {
            wb->data_pcm16[2u * i] = s_last_left;
            wb->data_pcm16[2u * i + 1u] = s_last_right;
        }
        s_pad_frames -= pad;
    }
    {
        const unsigned last = 2u * (BUFFER_FRAMES - 1u);

        s_last_left = wb->data_pcm16[last];
        s_last_right = wb->data_pcm16[last + 1u];
    }
#ifndef HGSS_PROFILE_OFF
    {
        const u64 ticks = svcGetSystemTick() - start;

        if (s_pmu) {
            u64 c1, i1, d1;

            pmu_read(&c1, &i1, &d1);
            __atomic_fetch_add(&s_pmu_cycles, c1 - c0, __ATOMIC_RELAXED);
            __atomic_fetch_add(&s_pmu_icache_miss, i1 - i0, __ATOMIC_RELAXED);
            __atomic_fetch_add(&s_pmu_dcache_read_miss, d1 - d0, __ATOMIC_RELAXED);
        }
        s_render_ticks += ticks;
        if (ticks > s_render_max) {
            s_render_max = ticks;
        }
        ++s_fills;
    }
#endif
    flush_for_dsp(wb->data_pcm16);
    ndspChnWaveBufAdd(0, wb);
}

static void audio_thread(void *arg) {
    (void)arg;
    while (__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
        LightEvent_Wait(&s_event);
        /* While parked, the DSP is about to be (or already) asleep. Leave
         * s_wave[] statuses and the sequencer clock in port_snd.c exactly
         * as they were, so resume continues from this position. */
        while (__atomic_load_n(&s_parked, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&s_park_ack, true, __ATOMIC_RELEASE);
            if (!__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
                break;
            }
            LightEvent_Wait(&s_event);
        }
        __atomic_store_n(&s_park_ack, false, __ATOMIC_RELEASE);
        if (!__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
            break;
        }
        unsigned queued = 0;
#ifndef HGSS_PROFILE_OFF
        const u64 wake = svcGetSystemTick();
        const uint32_t left = queued_frames();

        if (s_primed && left < s_low_water_frames) {
            s_low_water_frames = left;
        }
        ++s_wakes;
#endif
        for (unsigned i = 0; i < BUFFER_COUNT; ++i) {
            if (s_wave[i].status == NDSP_WBUF_QUEUED || s_wave[i].status == NDSP_WBUF_PLAYING) {
                ++queued;
            }
        }
        /* Decide the pad before filling: a pad queued after the fill loop
         * would only reach the next refill, not the one after the gap. */
        if (queued == 0 && s_primed) {
            ++s_underruns;
            s_pad_frames = UNDERRUN_PAD_FRAMES;
        }
        for (unsigned i = 0; i < BUFFER_COUNT; ++i) {
            if (s_wave[i].status == NDSP_WBUF_DONE || s_wave[i].status == NDSP_WBUF_FREE) {
                fill(&s_wave[i]);
            }
        }
        s_primed = true;
#ifndef HGSS_PROFILE_OFF
        {
            const u64 ticks = svcGetSystemTick() - wake;

            s_refill_ticks += ticks;
            if (ticks > s_refill_max) {
                s_refill_max = ticks;
            }
            if (s_fills >= REPORT_FILLS) {
                report();
                s_fills = 0;
                s_wakes = 0;
                s_refill_ticks = 0;
                s_render_ticks = 0;
                s_flush_ticks = 0;
            }
        }
#endif
    }
}

/* No NDSP output (no DSP firmware, no wave buffer, no audio thread): the DS
 * sound chip still has to be clocked. Otherwise sequences never finish, cries
 * never end, and a game wait on sound (the title's exit, for one) hangs forever.
 * Run the mixer on its own thread, as the NDSP audio thread does, and drop the
 * PCM. It shares s_running with the audio thread and is joined on the same
 * shutdown path. */
static int16_t s_silent_pcm[2 * 2048];
static uint32_t s_silent_phase;
/* Unclocked fractional tick*rate remainder carried across wake-ups, so a
 * long stall never loses time the way the old 2048-frame clamp did. */
static u64 s_silent_remainder;

static void silent_thread(void *arg) {
    (void)arg;
    u64 last = svcGetSystemTick();
    while (__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
        svcSleepThread(16ull * 1000ull * 1000ull);
        const u64 now = svcGetSystemTick();
        if (__atomic_load_n(&s_parked, __ATOMIC_ACQUIRE)) {
            /* Drop suspend/sleep elapsed time from the clock base, but
             * keep the sub-frame remainder and the sequencer state. */
            __atomic_store_n(&s_silent_park_ack, true, __ATOMIC_RELEASE);
            last = now;
            continue;
        }
        __atomic_store_n(&s_silent_park_ack, false, __ATOMIC_RELEASE);
        const u64 scaled = s_silent_remainder + (now - last) * 32768ull;
        u64 frames = scaled / SYSCLOCK_ARM11;

        last = now;
        s_silent_remainder = scaled % SYSCLOCK_ARM11;
        /* Render all elapsed frames in bounded chunks instead of clipping
         * them at 2048: alarms and sequences stay on the DS clock after a
         * long stall or a HOME/sleep gap. */
        while (frames != 0u) {
            const size_t chunk = frames > 2048u ? 2048u : (size_t)frames;

            NitroPort_SoundRender(s_silent_pcm, chunk);
            frames -= (u64)chunk;
        }
    }
}

bool kj_audio_init(void) {
    __atomic_store_n(&s_parked, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_park_ack, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_silent_park_ack, false, __ATOMIC_RELEASE);
    s_primed = false;
    s_underruns = 0u;
    s_pad_frames = 0u;
    s_last_left = 0;
    s_last_right = 0;
    s_silent_remainder = 0u;
    NitroPort_SoundSetInterpolation(SOUND_INTERPOLATE);
    if (R_FAILED(ndspInit())) {
        __atomic_store_n(&s_running, true, __ATOMIC_RELEASE);
        s_silent_thread = threadCreate(silent_thread, NULL, 16 * 1024, 0x19, 0, false);
        if (s_silent_thread != NULL) {
            kj_log("[audio] NDSP unavailable; clocking the DS sound chip on a silent thread");
        } else {
            __atomic_store_n(&s_running, false, __ATOMIC_RELEASE);
            kj_log(
                "[audio] NDSP unavailable and no silent thread; the game may hang on sound waits");
        }
        return false;
    }
    /* libctru starts the DSP in NDSP_CLIP_SOFT, a whole-mix limiter: a loud
     * cry or battle SFX pulls the music down with it. The DS has only a plain
     * clamp at its output, so NORMAL matches DS behaviour. Cited from libctru
     * ndsp/ndsp.h (ndspSetClippingMode, NDSP_CLIP_NORMAL) and coffeepot
     * ctr/engineering/audio.md, Effects and mixing. The B2W2 New-3DS port
     * documented the dip on hardware and fixed it the same way
     * (Pokemon-Black2-White2-New3ds/n3ds/source/audio.c:55-65); Azahar does
     * not emulate the limiter. */
    ndspSetClippingMode(NDSP_CLIP_NORMAL);
    s_data = linearAlloc(BUFFER_BYTES * BUFFER_COUNT);
    if (s_data == NULL) {
        ndspExit();
        return false;
    }
    memset(s_data, 0, BUFFER_BYTES * BUFFER_COUNT);
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    /* NDSP's native rate is 32728.498 Hz, not 32768. Interpolate the
     * resampler's fractional steps so the declared rate does not drop ~39.5
     * samples/s with one-sample discontinuities (coffeepot
     * ctr/engineering/audio.md, Formats; libctru ndsp/channel.h).
     * This is DSP resampling, separate from the DS-held samples selected by
     * SOUND_INTERPOLATE above. */
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, SAMPLE_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    {
        float mix[12] = {1.0f, 1.0f};
        ndspChnSetMix(0, mix);
    }
    for (unsigned i = 0; i < BUFFER_COUNT; ++i) {
        memset(&s_wave[i], 0, sizeof(s_wave[i]));
        s_wave[i].data_pcm16 = s_data + i * BUFFER_FRAMES * 2u;
        /* [hypothesis, unverified on hardware] coffeepot
         * ctr/engineering/audio.md, Formats: ndsp.h documents nsamples as
         * interleaved halfwords for PCM16, but 3ds-examples/audio/streaming
         * sets stereo frames. libctru copies nsamples unchanged into the DSP
         * sampleCount, so the two readings differ by 2x on stereo. The ports'
         * hardware session runs a single 32768 Hz tone to settle it before
         * changing this value. */
        s_wave[i].nsamples = BUFFER_FRAMES;
        s_wave[i].status = NDSP_WBUF_FREE;
    }
#ifndef HGSS_PROFILE_OFF
    s_low_water_frames = UINT32_MAX;
    s_dropped_base = ndspGetDroppedFrames();
#endif
    LightEvent_Init(&s_event, RESET_ONESHOT);
    __atomic_store_n(&s_running, true, __ATOMIC_RELEASE);
    /* One step below libctru's ndsp thread priority 0x18 (the highest
     * userland priority, coffeepot ctr/engineering/audio.md, The model, and
     * ctr/engineering/threading.md: lower numbers mean higher priority). At
     * 0x18 this worker tied with ndsp's own thread and delayed the DSP update;
     * 0x19 still outranks the main thread at 0x30. */
    s_thread = threadCreate(audio_thread, NULL, 32 * 1024, 0x19, 0, false);
    if (s_thread == NULL) {
        kj_log("[audio] cannot start the audio thread");
        __atomic_store_n(&s_running, false, __ATOMIC_RELEASE);
        ndspChnWaveBufClear(0);
        ndspExit();
        linearFree(s_data);
        s_data = NULL;
        memset(s_wave, 0, sizeof(s_wave));
        s_ready = false;
        return false;
    }
#ifndef HGSS_PROFILE_OFF
    pmu_begin();
#endif
    ndspSetCallback(ndsp_frame_callback, NULL);
    LightEvent_Signal(&s_event);
    s_ready = true;
    kj_log("[audio] NDSP 32768 Hz stereo, %u x %u frames, %s", BUFFER_COUNT, BUFFER_FRAMES,
           SOUND_INTERPOLATE ? "interpolated samples" : "held samples (DS)");
    return true;
}

/* No NDSP output and the silent clock thread could not start: clock the DS
 * sound chip from the game thread instead. Slow, but keeps sound waits
 * moving. */
void kj_audio_service(void) {
    if (s_ready || s_silent_thread != NULL ||
        __atomic_load_n(&s_parked, __ATOMIC_ACQUIRE)) {
        return;
    }
    s_silent_phase += 32768u;
    uint32_t frames = s_silent_phase / 60u;
    s_silent_phase -= frames * 60u;
    if (frames > 1024u) {
        frames = 1024u;
    }
    if (frames != 0) {
        NitroPort_SoundRender(s_silent_pcm, frames);
    }
}

void kj_audio_park(void) {
    if (!__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&s_parked, true, __ATOMIC_RELEASE);
    if (s_thread != NULL) {
        LightEvent_Signal(&s_event);
    }
    /* Sleep in short slices, never in a tight spin: the worker outranks
     * this thread and must be allowed to finish its current stretch. */
    for (;;) {
        const bool audio_parked =
            s_thread == NULL || __atomic_load_n(&s_park_ack, __ATOMIC_ACQUIRE);
        const bool silent_parked =
            s_silent_thread == NULL || __atomic_load_n(&s_silent_park_ack, __ATOMIC_ACQUIRE);

        if (audio_parked && silent_parked) {
            break;
        }
        if (!__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
            break;
        }
        svcSleepThread(1000000ull);
    }
}

void kj_audio_resume(void) {
    if (!__atomic_load_n(&s_running, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&s_parked, false, __ATOMIC_RELEASE);
    if (s_thread != NULL) {
        LightEvent_Signal(&s_event);
    }
}

void kj_audio_exit(void) {
    /* No new callbacks may race the shutdown: detach NDSP's callback first,
     * then publish stop, wake the audio thread, and join it. The silent clock
     * thread watches the same stop flag and is joined on this same path. Only
     * after both threads are gone are the thread-owned buffers and NDSP state
     * released. */
    if (s_ready) {
        ndspSetCallback(NULL, NULL);
    }
    __atomic_store_n(&s_running, false, __ATOMIC_RELEASE);
    if (s_thread != NULL) {
        LightEvent_Signal(&s_event);
        threadJoin(s_thread, U64_MAX);
        threadFree(s_thread);
        s_thread = NULL;
    }
    if (s_silent_thread != NULL) {
        threadJoin(s_silent_thread, U64_MAX);
        threadFree(s_silent_thread);
        s_silent_thread = NULL;
    }

    if (!s_ready) {
        return;
    }
#ifndef HGSS_PROFILE_OFF
    pmu_end();
#endif
    /* No queued wave buffer may point into s_data when it is freed.
     * libctru ndsp/channel.h (ndspChnWaveBufClear); coffeepot
     * ctr/engineering/audio.md, Pitfalls: stopping without clearing. */
    ndspChnWaveBufClear(0);
    ndspChnReset(0);
    ndspExit();
    linearFree(s_data);
    s_data = NULL;
    kj_log("[audio] stopped, %lu underruns", (unsigned long)s_underruns);
    s_ready = false;
}
