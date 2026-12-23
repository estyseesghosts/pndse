/*
 * port_sound_chip_output_internal.h: sound capture and the output stage.
 *
 * Part of port_sound_chip.c's translation unit: include it from there only.
 * The mixing kernels cross these parts, so they stay one unit.
 */
#ifndef PORT_SOUND_CHIP_OUTPUT_INTERNAL_H
#define PORT_SOUND_CHIP_OUTPUT_INTERNAL_H

#include "port_sound_chip_mix_internal.h"

/*
 * Sound capture (SNDCAP0CNT/SNDCAP1CNT, 0x508/0x509): bit 7 on, bit 3 PCM8
 * (else PCM16), bit 2 one-shot (else it loops over its buffer: the SDK's
 * SND_CAPTURE_REPEAT_YES is 0), bit 1 records channel 0/2 (else the left /
 * right mixer). It records at the rate of channel 1's / channel 3's timer,
 * the channel that plays its buffer back: NitroSystem's reverb records the
 * mix into a looping buffer and plays it back quietly on those channels.
 * (Bit 0, adding channel 1/3 into channel 0/2, isn't done: nothing in the
 * game uses it.)
 */
/*
 * A capture's settings for one NitroSound_Mix call. Within a call only the
 * capture itself writes its registers (a one-shot clears its enable bit),
 * and channel 1/3's timer does not change, so the control byte, buffer,
 * format and step are read once instead of for every output frame
 * (chatlog11 pass 2: prepared capture state). Recording still happens frame
 * by frame, in the same order relative to the channels that play the
 * buffer back, so reverb feedback is unchanged.
 */
typedef struct CaptureRun {
    NitroSoundCapture *cap;
    uint8_t *dst;
    uint32_t bufferSize;
    unsigned bytesPerSample;
    unsigned controlReg;
    uint8_t ctl;
    int recording;      /* on, with a usable buffer: frames record */
    int fromChannel;    /* bit 1: records channel 0/2, else the mixer */
} CaptureRun;

static void capture_prepare(NitroSoundChip *chip, unsigned slot, CaptureRun *run)
{
    NitroSoundCapture *cap = &chip->capture[slot];
    const unsigned base = 0x510u + slot * 8u;
    uint32_t period;

    run->cap = cap;
    run->controlReg = 0x508u + slot;
    run->ctl = reg8(run->controlReg);
    run->bytesPerSample = (run->ctl & 8u) ? 1u : 2u;
    run->bufferSize = (uint32_t)reg16(base + 4u) * 4u;
    run->dst = (uint8_t *)(uintptr_t)reg32(base);
    run->fromChannel = (run->ctl & 2u) != 0;
    run->recording = 0;
    if (!(run->ctl & 128u)) {
        cap->running = 0;
        return;
    }
    if (!cap->running) {
        cap->index = 0;
        cap->phase = 0;
        cap->running = 1;
    }
    if (!run->dst || run->bufferSize < run->bytesPerSample) {
        return;
    }
    period = 0x10000u - reg16(CHANNEL_BASE(slot ? 3u : 1u) + REG_TIMER);
    if (cap->stepPeriod != period || cap->stepRate != chip->outputRate) {
        cap->stepPeriod = period;
        cap->stepRate = chip->outputRate;
        cap->step = (SOUND_CLOCK << 32) / ((uint64_t)period * chip->outputRate);
    }
    run->recording = 1;
}

/* One output frame of a capture: what reading the registers every frame
 * gave (see capture_prepare). */
static void capture_frame(CaptureRun *run, int32_t signal)
{
    NitroSoundCapture *cap = run->cap;

    if (!run->recording) {
        return;
    }
    cap->phase += cap->step;
    while (cap->phase >= PHASE_ONE) {
        cap->phase -= PHASE_ONE;
        if (cap->index + run->bytesPerSample > run->bufferSize) {
            if (run->ctl & 4u) {        /* one-shot: done */
                put8(run->controlReg, (uint8_t)(run->ctl & 127u));
                cap->running = 0;
                run->recording = 0;
                return;
            }
            cap->index = 0;
        }
        if (run->bytesPerSample == 1u) {
            run->dst[cap->index] = (uint8_t)((int8_t)(saturate(signal) >> 8));
        } else {
            int16_t value = saturate(signal);
            run->dst[cap->index] = (uint8_t)value;
            run->dst[cap->index + 1u] = (uint8_t)((uint16_t)value >> 8);
        }
        cap->index += run->bytesPerSample;
    }
}

/*
 * The output stage for a block: master volume, the headroom shift, 16-bit
 * saturation, one word per stereo frame. The left sample is the low
 * halfword (little-endian), as two halfword stores gave; frames are 4 bytes,
 * so each word store is aligned. Master volume 127 is the identity
 * ((x * 127) / 127 is x exactly; |x| stays far below 2^31 / 127), so the
 * division is skipped then (coffeepot cpu-optimization: specialise the
 * common case). sat16 is ARMv6 SSAT.
 */
/* Two saturated 16-bit samples in one word, left in the low halfword:
 * ARMv6 PKHBT packs them in one instruction where GCC used UXTH and ORR
 * (coffeepot cpu-optimization: ARMv6 packed instructions in ordinary
 * registers). The samples are already in 16-bit range (sat16). */
static inline uint32_t pack_stereo(int32_t left, int32_t right)
{
#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 6
    uint32_t word;

    __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(word) : "r"(left), "r"(right));
    return word;
#else
    return (uint32_t)(uint16_t)left | ((uint32_t)right << 16);
#endif
}

#ifdef NITRO_SOUND_EXACT_MIX
static void output_block(int16_t *stereo, const int32_t *L, const int32_t *R, size_t frames,
                         int32_t masterVolume, unsigned shift)
{
    uint32_t *out = (uint32_t *)(void *)stereo;
    size_t i;

    if (masterVolume == 127) {
        for (i = 0; i < frames; ++i) {
            out[i] = pack_stereo(sat16(L[i] >> shift), sat16(R[i] >> shift));
        }
        return;
    }
    for (i = 0; i < frames; ++i) {
        const int32_t left = sat16(((L[i] * masterVolume) / 127) >> shift);
        const int32_t right = sat16(((R[i] * masterVolume) / 127) >> shift);

        out[i] = pack_stereo(left, right);
    }
}

#else
/* The ordinary path's output stage: output_block from interleaved sums. */
static void output_ordinary(int16_t *stereo, const int32_t *mix, size_t frames,
                            int32_t masterVolume, unsigned shift)
{
    uint32_t *out = (uint32_t *)(void *)stereo;
    size_t i;

    if (masterVolume == 127) {
        const unsigned down = MIX_FRACTION_BITS + shift;

        for (i = 0; i < frames; ++i) {
            out[i] = pack_stereo(sat16(mix[2u * i] >> down), sat16(mix[2u * i + 1u] >> down));
        }
        return;
    }
    for (i = 0; i < frames; ++i) {
        const int32_t left = (mix[2u * i] >> MIX_FRACTION_BITS) * masterVolume;
        const int32_t right = (mix[2u * i + 1u] >> MIX_FRACTION_BITS) * masterVolume;

        out[i] = pack_stereo(sat16((left / 127) >> shift), sat16((right / 127) >> shift));
    }
}
#endif

#endif
