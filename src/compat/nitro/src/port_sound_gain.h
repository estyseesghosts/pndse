/*
 * Fixed-point channel gains for the sound mixer's ordinary path.
 *
 * Volume, shift and pan do not change within a mix, so they become one gain
 * per side. A sample then costs one multiply-accumulate per side (ARMv6
 * SMLAWB) instead of three divisions by 127, two of them after a truncation.
 * The mix keeps MIX_FRACTION_BITS below the 16-bit sample, as the DS's own
 * mixer keeps fraction bits until its output stage (GBATEK, sound).
 *
 * Range: a gain is at most 2^(16 + MIX_FRACTION_BITS), so one channel adds at
 * most 2^(15 + MIX_FRACTION_BITS) and sixteen stay below 2^28.
 */
#ifndef NITRO_PORT_SOUND_GAIN_H
#define NITRO_PORT_SOUND_GAIN_H

#include <stdint.h>

#if defined(__ARM_FEATURE_DSP)
#include <arm_acle.h>
#endif

#define MIX_FRACTION_BITS 8u

/* ceil(2^40 / (127 * 127)): full volume, hard panned, is exactly 1.0. */
#define MIX_GAIN_SCALE 68169858u

/* The gain of one side: volume and pan are 0..127, shift is 0, 1, 2 or 4. */
static inline int32_t mix_gain(int32_t volume, int32_t pan, unsigned shift)
{
    const uint32_t product = (uint32_t)volume * (uint32_t)pan;

    return (int32_t)(((uint64_t)product * MIX_GAIN_SCALE) >> (16u + shift));
}

/* sum + sample * gain, with MIX_FRACTION_BITS kept. */
static inline int32_t mix_accumulate(int32_t sum, int32_t gain, int16_t sample)
{
#if defined(__ARM_FEATURE_DSP)
    return __smlawb(gain, sample, sum);
#else
    return sum + (int32_t)(((int64_t)gain * sample) >> 16);
#endif
}

#endif
