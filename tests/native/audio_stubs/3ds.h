/* Minimal 3ds.h stand-in for the host audio unit test. Not for console builds. */
#ifndef KJ_TEST_AUDIO_3DS_H
#define KJ_TEST_AUDIO_3DS_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef int Result;

#define R_FAILED(r) ((r) != 0)
#define U64_MAX UINT64_MAX
#define CUR_PROCESS_HANDLE 0xFFFF8001u
#define SYSCLOCK_ARM11 268111856ull
#define BIT(n) (1u << (n))
#define RESET_ONESHOT 0
#define RESET_STICKY 1

typedef struct kj_test_thread {
    pthread_t pthread;
    void (*entry)(void *);
    void *arg;
} *Thread;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool signaled;
} LightEvent;

typedef struct {
    int16_t *data_pcm16;
    uint32_t nsamples;
    uint32_t status;
    uint32_t offset;
    uint32_t length;
    bool looping;
} ndspWaveBuf;

enum {
    NDSP_WBUF_FREE = 0,
    NDSP_WBUF_QUEUED,
    NDSP_WBUF_PLAYING,
    NDSP_WBUF_DONE
};
enum { NDSP_INTERP_NONE = 0, NDSP_INTERP_LINEAR, NDSP_INTERP_POLYPHASE };
enum { NDSP_FORMAT_STEREO_PCM16 = 0x0A };
enum { NDSP_OUTPUT_STEREO = 1 };
enum { NDSP_CLIP_NORMAL = 0, NDSP_CLIP_SOFT = 1 };

enum {
    PERFCOUNTEROP_ENABLE,
    PERFCOUNTEROP_DISABLE,
    PERFCOUNTEROP_SET_VIRTUAL_COUNTER_ENABLED,
    PERFCOUNTEROP_SET_EVENT,
    PERFCOUNTEROP_RESET,
    PERFCOUNTEROP_GET_VALUE,
    PERFCOUNTERREG_CORE_COUNT_REG_0,
    PERFCOUNTERREG_CORE_COUNT_REG_1,
    PERFCOUNTERREG_CORE_CYCLE_COUNTER,
    PERFCOUNTEREVT_CORE_INST_CACHE_MISS,
    PERFCOUNTEREVT_CORE_DATA_CACHE_READ_MISS,
    PERFCOUNTEREVT_CORE_CYCLE_COUNT
};

Result ndspInit(void);
void ndspExit(void);
void ndspSetClippingMode(int mode);
void ndspSetOutputMode(int mode);
void ndspChnReset(int ch);
void ndspChnSetInterp(int ch, int interp);
void ndspChnSetRate(int ch, float rate);
void ndspChnSetFormat(int ch, int format);
void ndspChnSetMix(int ch, float mix[12]);
void ndspChnWaveBufAdd(int ch, ndspWaveBuf *wb);
void ndspChnWaveBufClear(int ch);
uint32_t ndspChnGetSamplePos(int ch);
uint32_t ndspGetDroppedFrames(void);
void ndspSetCallback(void (*cb)(void *), void *arg);
void *linearAlloc(size_t size);
void linearFree(void *ptr);

Thread threadCreate(void (*entry)(void *), void *arg, size_t stack_size, int prio, int core,
                    bool detached);
void threadJoin(Thread thread, u64 timeout);
void threadFree(Thread thread);
void LightEvent_Init(LightEvent *event, int reset_type);
void LightEvent_Signal(LightEvent *event);
void LightEvent_Wait(LightEvent *event);

u64 svcGetSystemTick(void);
void svcSleepThread(u64 nanoseconds);
void svcFlushProcessDataCache(u32 handle, u32 addr, u32 size);
void DSP_FlushDataCache(const void *addr, size_t size);
Result svcControlPerformanceCounter(u64 *out, int op, int reg, u64 flags);

#endif
