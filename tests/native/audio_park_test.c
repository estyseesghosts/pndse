/*
 * Host unit test for src/audio/audio.c against a deterministic 3ds.h stand-in.
 *
 * Covers the P4 audio seam and underrun/clock fixes without console hardware:
 *  1. kj_audio_park / kj_audio_resume: a parked worker consumes no frames, and
 *     the resumed worker continues from the pre-park sequencer position;
 *  2. underruns are padded with the last sample rather than popping from
 *     silence;
 *  3. the silent-fallback clock carries elapsed time across a long stall
 *     instead of clamping it at 2048 frames;
 *  4. NDSP setup matches the hardware pass (NORMAL clipping, LINEAR interp,
 *     worker priority 0x19) and every linearFree is preceded by
 *     ndspChnWaveBufClear.
 */
#include "3ds.h"

#include "audio/audio.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HISTORY_CAPACITY 256u

typedef struct {
    uint32_t frames;
    int16_t stereo[2 * 512];
} Submitted;

static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_render_cv = PTHREAD_COND_INITIALIZER;
static Submitted s_history[HISTORY_CAPACITY];
static uint32_t s_submit_count;
static uint32_t s_render_frames;
static uint32_t s_render_calls;
static uint32_t s_max_render_chunk;
static int16_t s_first_after_resume;
static bool s_record_after_resume;
static uint64_t s_virtual_tick;
static uint64_t s_stall_ticks;
static bool s_ndsp_fail;
static int s_clip_mode = -1;
static int s_interp = -1;
static int s_audio_prio = -1;
static int s_silent_prio = -1;
static int s_last_prio = -1;
static uint32_t s_clear_calls;
static uint32_t s_free_calls;
static bool s_channel_cleared = true;
static const char *s_audit_failure;
static ndspWaveBuf *s_queued[4];
static uint32_t s_queued_count;
static uint32_t s_sample_pos;
static void (*s_cb)(void *);
static void *s_cb_arg;
static void *s_alloc;

static void fail(const char *message) {
    fprintf(stderr, "FAIL audio park: %s\n", message);
    exit(1);
}

static void check(bool condition, const char *message) {
    if (!condition) {
        fail(message);
    }
}

static int64_t now_ms(void) {
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool wait_frames(uint32_t target, int64_t timeout_ms) {
    const int64_t deadline = now_ms() + timeout_ms;

    pthread_mutex_lock(&s_mu);
    while (s_render_frames < target) {
        const int64_t left = deadline - now_ms();
        if (left <= 0) {
            pthread_mutex_unlock(&s_mu);
            return false;
        }
        struct timespec ts = {left / 1000, (left % 1000) * 1000000L};
        pthread_cond_timedwait(&s_render_cv, &s_mu, &ts);
    }
    pthread_mutex_unlock(&s_mu);
    return true;
}

static bool wait_submits(uint32_t target, int64_t timeout_ms) {
    const int64_t deadline = now_ms() + timeout_ms;

    pthread_mutex_lock(&s_mu);
    while (s_submit_count < target) {
        const int64_t left = deadline - now_ms();
        if (left <= 0) {
            pthread_mutex_unlock(&s_mu);
            return false;
        }
        struct timespec ts = {left / 1000, (left % 1000) * 1000000L};
        pthread_cond_timedwait(&s_render_cv, &s_mu, &ts);
    }
    pthread_mutex_unlock(&s_mu);
    return true;
}

/* 3ds.h stand-in. */
void kj_log(const char *fmt, ...) {
    (void)fmt;
}

Result ndspInit(void) {
    pthread_mutex_lock(&s_mu);
    const Result result = s_ndsp_fail ? -1 : 0;
    pthread_mutex_unlock(&s_mu);
    return result;
}

void ndspExit(void) {
}

void ndspSetClippingMode(int mode) {
    pthread_mutex_lock(&s_mu);
    s_clip_mode = mode;
    pthread_mutex_unlock(&s_mu);
}

void ndspSetOutputMode(int mode) {
    (void)mode;
}

void ndspChnReset(int ch) {
    (void)ch;
    pthread_mutex_lock(&s_mu);
    s_channel_cleared = true;
    pthread_mutex_unlock(&s_mu);
}

void ndspChnSetInterp(int ch, int interp) {
    (void)ch;
    pthread_mutex_lock(&s_mu);
    s_interp = interp;
    pthread_mutex_unlock(&s_mu);
}

void ndspChnSetRate(int ch, float rate) {
    (void)ch;
    (void)rate;
}

void ndspChnSetFormat(int ch, int format) {
    (void)ch;
    (void)format;
}

void ndspChnSetMix(int ch, float mix[12]) {
    (void)ch;
    (void)mix;
}

void ndspChnWaveBufAdd(int ch, ndspWaveBuf *wb) {
    (void)ch;
    pthread_mutex_lock(&s_mu);
    check(s_submit_count < HISTORY_CAPACITY, "submitted buffer history overflow");
    check(wb->nsamples == 512u, "unexpected nsamples");
    Submitted *entry = &s_history[s_submit_count++];

    entry->frames = wb->nsamples;
    memcpy(entry->stereo, wb->data_pcm16, sizeof(entry->stereo));
    wb->status = NDSP_WBUF_QUEUED;
    s_queued[s_queued_count++] = wb;
    s_channel_cleared = false;
    pthread_cond_broadcast(&s_render_cv);
    pthread_mutex_unlock(&s_mu);
}

void ndspChnWaveBufClear(int ch) {
    (void)ch;
    pthread_mutex_lock(&s_mu);
    ++s_clear_calls;
    for (unsigned i = 0u; i < s_queued_count; ++i) {
        s_queued[i]->status = NDSP_WBUF_FREE;
    }
    s_queued_count = 0u;
    s_channel_cleared = true;
    pthread_mutex_unlock(&s_mu);
}

uint32_t ndspChnGetSamplePos(int ch) {
    (void)ch;
    pthread_mutex_lock(&s_mu);
    const uint32_t pos = s_sample_pos;
    pthread_mutex_unlock(&s_mu);
    return pos;
}

uint32_t ndspGetDroppedFrames(void) {
    return 0u;
}

void ndspSetCallback(void (*cb)(void *), void *arg) {
    pthread_mutex_lock(&s_mu);
    s_cb = cb;
    s_cb_arg = arg;
    pthread_mutex_unlock(&s_mu);
}

void *linearAlloc(size_t size) {
    void *ptr = NULL;

    if (posix_memalign(&ptr, 32u, size) != 0) {
        return NULL;
    }
    memset(ptr, 0, size);
    pthread_mutex_lock(&s_mu);
    s_alloc = ptr;
    pthread_mutex_unlock(&s_mu);
    return ptr;
}

void linearFree(void *ptr) {
    pthread_mutex_lock(&s_mu);
    ++s_free_calls;
    if (!s_channel_cleared && s_audit_failure == NULL) {
        s_audit_failure = "linearFree with queued NDSP wave buffers";
    }
    pthread_mutex_unlock(&s_mu);
    free(ptr);
}

static void *thread_trampoline(void *arg) {
    Thread thread = (Thread)arg;

    thread->entry(thread->arg);
    return NULL;
}

Thread threadCreate(void (*entry)(void *), void *arg, size_t stack_size, int prio, int core,
                    bool detached) {
    (void)stack_size;
    (void)core;
    (void)detached;
    Thread thread = (Thread)calloc(1u, sizeof(*thread));

    if (thread == NULL) {
        return NULL;
    }
    thread->entry = entry;
    thread->arg = arg;
    if (pthread_create(&thread->pthread, NULL, thread_trampoline, thread) != 0) {
        free(thread);
        return NULL;
    }
    pthread_mutex_lock(&s_mu);
    s_last_prio = prio;
    if (prio == 0x19) {
        if (s_audio_prio < 0) {
            s_audio_prio = prio;
        } else {
            s_silent_prio = prio;
        }
    }
    pthread_mutex_unlock(&s_mu);
    return thread;
}

void threadJoin(Thread thread, u64 timeout) {
    (void)timeout;
    pthread_join(thread->pthread, NULL);
}

void threadFree(Thread thread) {
    free(thread);
}

void LightEvent_Init(LightEvent *event, int reset_type) {
    (void)reset_type;
    pthread_mutex_init(&event->mu, NULL);
    pthread_cond_init(&event->cv, NULL);
    event->signaled = false;
}

static unsigned s_signal_count;

void LightEvent_Signal(LightEvent *event) {
    ++s_signal_count;
    pthread_mutex_lock(&event->mu);
    event->signaled = true;
    pthread_cond_broadcast(&event->cv);
    pthread_mutex_unlock(&event->mu);
}

void LightEvent_Wait(LightEvent *event) {
    pthread_mutex_lock(&event->mu);
    while (!event->signaled) {
        pthread_cond_wait(&event->cv, &event->mu);
    }
    event->signaled = false;
    pthread_mutex_unlock(&event->mu);
}

u64 svcGetSystemTick(void) {
    pthread_mutex_lock(&s_mu);
    const u64 tick = s_virtual_tick;
    pthread_mutex_unlock(&s_mu);
    return tick;
}

void svcSleepThread(u64 nanoseconds) {
    pthread_mutex_lock(&s_mu);
    if (s_stall_ticks != 0u) {
        s_virtual_tick += s_stall_ticks;
        s_stall_ticks = 0u;
    } else {
        s_virtual_tick += nanoseconds * SYSCLOCK_ARM11 / 1000000000ull;
    }
    pthread_mutex_unlock(&s_mu);
    usleep(200u);
}

void svcFlushProcessDataCache(u32 handle, u32 addr, u32 size) {
    (void)handle;
    (void)addr;
    (void)size;
}

void DSP_FlushDataCache(const void *addr, size_t size) {
    (void)addr;
    (void)size;
}

Result svcControlPerformanceCounter(u64 *out, int op, int reg, u64 flags) {
    (void)op;
    (void)reg;
    (void)flags;
    *out = 0u;
    return -1;
}

void NitroPort_SoundSetInterpolation(int enabled) {
    (void)enabled;
}

void NitroPort_SoundRender(int16_t *stereo, size_t frames) {
    pthread_mutex_lock(&s_mu);
    const uint32_t base = s_render_frames;

    ++s_render_calls;
    s_render_frames += (uint32_t)frames;
    if (frames > s_max_render_chunk) {
        s_max_render_chunk = (uint32_t)frames;
    }
    if (s_record_after_resume) {
        s_first_after_resume = (int16_t)(base & 0x7FFFu);
        s_record_after_resume = false;
    }
    pthread_cond_broadcast(&s_render_cv);
    pthread_mutex_unlock(&s_mu);
    for (size_t i = 0u; i < frames; ++i) {
        stereo[2u * i] = (int16_t)((base + i) & 0x7FFFu);
        stereo[2u * i + 1u] = (int16_t)((base + i + 1u) & 0x7FFFu);
    }
}

/* Test-side NDSP clocking. */
static void fire_callback(void) {
    pthread_mutex_lock(&s_mu);
    void (*cb)(void *) = s_cb;
    void *arg = s_cb_arg;
    pthread_mutex_unlock(&s_mu);
    if (cb != NULL) {
        cb(arg);
    }
}

static bool advance_one(void) {
    pthread_mutex_lock(&s_mu);
    unsigned idx = 0u;

    while (idx < s_queued_count && s_queued[idx]->status != NDSP_WBUF_QUEUED) {
        ++idx;
    }
    if (idx == s_queued_count) {
        pthread_mutex_unlock(&s_mu);
        return false;
    }
    s_queued[idx]->status = NDSP_WBUF_DONE;
    for (unsigned i = idx + 1u; i < s_queued_count; ++i) {
        s_queued[i - 1u] = s_queued[i];
    }
    --s_queued_count;
    s_sample_pos += 512u;
    pthread_mutex_unlock(&s_mu);
    fire_callback();
    return true;
}

static void drain_all(void) {
    pthread_mutex_lock(&s_mu);
    for (unsigned i = 0u; i < s_queued_count; ++i) {
        s_queued[i]->status = NDSP_WBUF_DONE;
        s_queued[i] = NULL;
    }
    s_queued_count = 0u;
    s_sample_pos += 512u;
    pthread_mutex_unlock(&s_mu);
    fire_callback();
}

static void reset_mock(void) {
    pthread_mutex_lock(&s_mu);
    s_submit_count = 0u;
    s_render_frames = 0u;
    s_render_calls = 0u;
    s_max_render_chunk = 0u;
    s_queued_count = 0u;
    s_sample_pos = 0u;
    s_record_after_resume = false;
    s_stall_ticks = 0u;
    s_ndsp_fail = false;
    s_audio_prio = -1;
    s_silent_prio = -1;
    s_last_prio = -1;
    s_clear_calls = 0u;
    s_free_calls = 0u;
    s_audit_failure = NULL;
    pthread_mutex_unlock(&s_mu);
}

static void test_park_resume(void) {
    reset_mock();
    check(kj_audio_init(), "NDSP init should succeed");
    pthread_mutex_lock(&s_mu);
    check(s_clip_mode == NDSP_CLIP_NORMAL, "clipping mode is not NORMAL");
    check(s_interp == NDSP_INTERP_LINEAR, "interpolation is not LINEAR");
    check(s_audio_prio == 0x19, "audio worker priority is not 0x19");
    pthread_mutex_unlock(&s_mu);
    check(wait_submits(4u, 3000), "initial buffers were not queued");
    const unsigned signals = s_signal_count;
    fire_callback();
    check(s_signal_count == signals, "full queue woke the mixer");
    for (unsigned i = 0u; i < 3u; ++i) {
        check(advance_one(), "no queued buffer to advance");
    }
    check(wait_frames(2048u + 3u * 512u, 3000), "steady-state refills did not happen");

    pthread_mutex_lock(&s_mu);
    const uint32_t before = s_render_frames;
    s_record_after_resume = true;
    pthread_mutex_unlock(&s_mu);

    kj_audio_park();
    for (unsigned i = 0u; i < 5u; ++i) {
        advance_one();
        usleep(3000u);
        pthread_mutex_lock(&s_mu);
        const uint32_t now = s_render_frames;
        pthread_mutex_unlock(&s_mu);
        check(now == before, "parked worker consumed frames");
    }

    kj_audio_resume();
    check(wait_frames(before + 1u, 3000), "resumed worker never consumed again");
    pthread_mutex_lock(&s_mu);
    const int16_t first = s_first_after_resume;
    pthread_mutex_unlock(&s_mu);
    check(first == (int16_t)(before & 0x7FFFu), "resume did not continue from pre-park position");

    kj_audio_exit();
    printf("PASS park/resume: parked worker consumed 0 frames, resumed at frame %lu\n",
           (unsigned long)before);
}

static void test_underrun_padding(void) {
    reset_mock();
    check(kj_audio_init(), "NDSP init should succeed");
    check(wait_frames(2048u, 3000), "initial buffers were not filled");
    kj_audio_park();

    pthread_mutex_lock(&s_mu);
    const uint32_t mark = s_submit_count;
    check(mark >= 4u, "not enough submitted buffers");
    const int16_t last_left = s_history[mark - 1u].stereo[2u * 511u];
    const int16_t last_right = s_history[mark - 1u].stereo[2u * 511u + 1u];
    pthread_mutex_unlock(&s_mu);

    drain_all();
    kj_audio_resume();
    check(wait_submits(mark + 4u, 3000), "underrun buffers were not refilled");
    kj_audio_park();

    pthread_mutex_lock(&s_mu);
    const Submitted *first = &s_history[mark];
    for (unsigned i = 0u; i < 160u; ++i) {
        check(first->stereo[2u * i] == last_left && first->stereo[2u * i + 1u] == last_right,
              "underrun pad did not hold the last sample");
    }
    pthread_mutex_unlock(&s_mu);

    kj_audio_exit();
    printf("PASS underrun: leading 160 frames hold last sample (%d, %d)\n", last_left,
           last_right);
}

static void test_silent_clock_carry(void) {
    reset_mock();
    pthread_mutex_lock(&s_mu);
    s_ndsp_fail = true;
    pthread_mutex_unlock(&s_mu);

    check(!kj_audio_init(), "NDSP failure path should return false");
    pthread_mutex_lock(&s_mu);
    check(s_last_prio == 0x19, "silent worker priority is not 0x19");
    const uint32_t base = s_render_frames;
    s_stall_ticks = 2ull * SYSCLOCK_ARM11; /* 2 s == 65536 frames */
    pthread_mutex_unlock(&s_mu);

    check(wait_frames(base + 65000u, 4000), "silent clock lost time past the 2048-frame clamp");
    kj_audio_park();
    kj_audio_exit();

    pthread_mutex_lock(&s_mu);
    check(s_max_render_chunk <= 2048u, "silent render chunk exceeded the buffer bound");
    const uint32_t rendered = s_render_frames - base;
    pthread_mutex_unlock(&s_mu);
    printf("PASS silent clock: rendered %lu frames across a 2 s stall in <=2048-frame chunks\n",
           (unsigned long)rendered);
}

int main(void) {
    test_park_resume();
    test_underrun_padding();
    test_silent_clock_carry();
    check(s_audit_failure == NULL, s_audit_failure);
    check(s_clear_calls >= s_free_calls, "linearFree without ndspChnWaveBufClear");
    printf("PASS audio hardware setup: NORMAL clip, LINEAR interp, prio 0x19, clear-before-free\n");
    return 0;
}
