/*
 * port_sound_chip_internal.h: build switches, profile counters, register and
 * sample access and the ADPCM tables.
 *
 * Part of port_sound_chip.c's translation unit: include it from there only.
 * The mixing kernels cross these parts, so they stay one unit.
 */
#ifndef PORT_SOUND_CHIP_INTERNAL_H
#define PORT_SOUND_CHIP_INTERNAL_H

#include <nitro_port_sound_chip.h>
#include "port_sound_gain.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

#define SOUND_CLOCK 16756991ull
#define PHASE_ONE (1ull << 32)
#define CHANNEL_BASE(ch) (0x400u + (unsigned)(ch) * 16u)
#define REG_CNT 0u
#define REG_SAD 4u
#define REG_TIMER 8u
#define REG_LOOP 10u
#define REG_LENGTH 12u

#ifdef NITRO_SOUND_STATS
/* Test-only frame hook (sdat_render): the mixer runs one frame per block, so
 * each event lands on its frame. Blocks give what frame-by-frame mixing gives
 * (see mix_block); sdat_render's release build checks that on real output. */
#define MIX_BLOCK 1
static NitroSoundFrameFn sFrameFn;
static void *sFrameArg;
static NitroSoundFrame sFrame;
static uint32_t sFrameIndex;
#define STATS_EVENT(channel, bit)                                                                  \
    do {                                                                                           \
        if (sFrameFn) {                                                                            \
            sFrame.event[(channel)] |= (uint8_t)(bit);                                             \
        }                                                                                          \
    } while (0)
#define STATS_CHANNEL_OF(base) (((base) - 0x400u) / 16u)
#define STATS_TAP(c, i, v)                                                                         \
    do {                                                                                           \
        if ((c)->tap) {                                                                            \
            (c)->tap[(i)] = (v);                                                                   \
        }                                                                                          \
    } while (0)
#else
/* Frames per block. port_snd.c mixes in stretches up to the next sequencer
 * tick, 170-171 frames; a 192-frame block takes a whole stretch at once
 * instead of 128 + 43 (chatlog11 pass 2A). Unicorn bench: 96 -0.2%, 176 and
 * 192 -2.5%, 256 -2.4% instructions against 128; the ordinary path's arrays
 * (2 x 768 bytes, plus the channel's 768-byte samples and run) stay far
 * inside the 16 KiB data cache. The general path's eight arrays take 6 KiB
 * of the audio thread's 32 KiB stack. */
#ifdef NITRO_SOUND_MIX_BLOCK
#define MIX_BLOCK NITRO_SOUND_MIX_BLOCK
#else
#define MIX_BLOCK 192
#endif
#define STATS_EVENT(channel, bit) ((void)0)
#define STATS_CHANNEL_OF(base) 0u
#define STATS_TAP(c, i, v) ((void)0)
#endif

#ifndef HGSS_PROFILE_OFF
/*
 * Profile builds only (HGSS_PROFILE=on): where the mixer's time goes, for
 * port_snd.c's [sndstage] and [sndadpcm] lines. Stage times are sampled: one
 * NitroSound_Mix call in PROF_SAMPLE_PERIOD reads the clock around each stage
 * (coffeepot ctr/engineering/performance.md: sample rather than time every
 * call; each read costs a system call). The clock is the 3DS tick counter,
 * handed in by port_snd.c (this file includes no platform headers).
 * Counters only; no mixing arithmetic depends on them.
 */
#define PROF_SAMPLE_PERIOD 16u
#define PROF_SOURCE_SLOTS 256u
static uint64_t (*sProfClock)(void);
static unsigned sProfCountdown;
static int sProfTiming;
static uint64_t sProfStage[NITRO_SOUND_STAGE_COUNT];
static uint64_t sProfSampledChannelFrames;
static uint64_t sProfSampledFrames;
static uint64_t sProfSampledCalls;
/* ADPCM reuse: nibbles decoded, of them while the decoder state came from
 * the data alone (adpcmClean: a decoded-sample cache could serve them), key
 * ons, and the distinct sounds started (address and length) in the window. */
static uint64_t sProfDecoded;
static uint64_t sProfDecodedClean;
static uint64_t sProfKeyOns;
static uint32_t sProfSourceAddr[PROF_SOURCE_SLOTS];
static uint32_t sProfSourceBytes[PROF_SOURCE_SLOTS];
static unsigned sProfSources;
static uint64_t sProfSourceTotalBytes;
static unsigned sProfSourceOverflow;
#define PROF_NOW() (sProfTiming ? sProfClock() : 0u)
#define PROF_ADD(stage, start)                                                                     \
    do {                                                                                           \
        if (sProfTiming) {                                                                         \
            sProfStage[(stage)] += sProfClock() - (start);                                         \
        }                                                                                          \
    } while (0)
#define PROF_DECODE(clean)                                                                         \
    do {                                                                                           \
        ++sProfDecoded;                                                                            \
        sProfDecodedClean += (clean) ? 1u : 0u;                                                    \
    } while (0)

static void prof_note_keyon(uint32_t addr, uint32_t bytes) {
    unsigned slot = (addr >> 2) % PROF_SOURCE_SLOTS;
    unsigned probe;

    ++sProfKeyOns;
    for (probe = 0; probe < PROF_SOURCE_SLOTS; ++probe) {
        unsigned at = (slot + probe) % PROF_SOURCE_SLOTS;

        if (sProfSourceAddr[at] == addr && sProfSourceBytes[at] == bytes) {
            return;
        }
        if (sProfSourceAddr[at] == 0u) {
            if (sProfSources >= PROF_SOURCE_SLOTS * 3u / 4u) {
                ++sProfSourceOverflow;
                return;
            }
            sProfSourceAddr[at] = addr;
            sProfSourceBytes[at] = bytes;
            ++sProfSources;
            sProfSourceTotalBytes += bytes;
            return;
        }
    }
}
#else
#define PROF_NOW() 0u
#define PROF_ADD(stage, start) ((void)(start))
#define PROF_DECODE(clean) ((void)0)
#endif

static unsigned char reg8(unsigned offset) {
    return NitroPort_SoundRegisters[offset];
}

static uint16_t reg16(unsigned offset) {
    return (uint16_t)(reg8(offset) | ((uint16_t)reg8(offset + 1) << 8));
}

static uint32_t reg32(unsigned offset) {
    return (uint32_t)reg16(offset) | ((uint32_t)reg16(offset + 2) << 16);
}

static void put8(unsigned offset, uint8_t value) {
    NitroPort_SoundRegisters[offset] = value;
}

static void put32(unsigned offset, uint32_t value) {
    put8(offset, (uint8_t)value);
    put8(offset + 1, (uint8_t)(value >> 8));
    put8(offset + 2, (uint8_t)(value >> 16));
    put8(offset + 3, (uint8_t)(value >> 24));
}

static int16_t saturate(int32_t value) {
#ifdef HGSS_SND_ADPCM
    /* Ternary form so ARM builds emit predicated movs (verified: SSAT,
     * no branches, in the device object); bit-identical to the branched
     * form (host differential proof). Rides the ADPCM diet flag so the
     * hardware A/B measures one change. */
    int32_t v = value < INT16_MIN ? INT16_MIN : value;
    v = v > INT16_MAX ? INT16_MAX : v;
    return (int16_t)v;
#else
    if (value < INT16_MIN) {
        return INT16_MIN;
    }
    if (value > INT16_MAX) {
        return INT16_MAX;
    }
    return (int16_t)value;
#endif
}

static int8_t pcm8(const uint8_t *data, uint32_t offset) {
    return (int8_t)data[offset];
}

static int16_t pcm16(const uint8_t *data, uint32_t offset) {
    return (int16_t)((unsigned)data[offset] | ((unsigned)data[offset + 1] << 8));
}

static const uint16_t sStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,   21,    23,
    25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,   73,    80,
    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,  253,   279,
    307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,  876,   963,
    1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749, 3024,  3327,
    3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
/* Exact sums of the separately truncated ADPCM shifts. 1,424 bytes
 * replaces three bit tests and additions per decoded sample. See Coffeepot
 * ctr/engineering/cpu-optimization.md (small tables and branch costs).
 * Do not replace with step*(2*code+1)/8: its rounding differs. */
static const uint16_t sAdpcmDelta[89][8] = {
    {0, 1, 3, 4, 7, 8, 10, 11},
    {1, 3, 5, 7, 9, 11, 13, 15},
    {1, 3, 5, 7, 10, 12, 14, 16},
    {1, 3, 6, 8, 11, 13, 16, 18},
    {1, 3, 6, 8, 12, 14, 17, 19},
    {1, 4, 7, 10, 13, 16, 19, 22},
    {1, 4, 7, 10, 14, 17, 20, 23},
    {1, 4, 8, 11, 15, 18, 22, 25},
    {2, 6, 10, 14, 18, 22, 26, 30},
    {2, 6, 10, 14, 19, 23, 27, 31},
    {2, 6, 11, 15, 21, 25, 30, 34},
    {2, 7, 12, 17, 23, 28, 33, 38},
    {2, 7, 13, 18, 25, 30, 36, 41},
    {3, 9, 15, 21, 28, 34, 40, 46},
    {3, 10, 17, 24, 31, 38, 45, 52},
    {3, 10, 18, 25, 34, 41, 49, 56},
    {4, 12, 21, 29, 38, 46, 55, 63},
    {4, 13, 22, 31, 41, 50, 59, 68},
    {5, 15, 25, 35, 46, 56, 66, 76},
    {5, 16, 27, 38, 50, 61, 72, 83},
    {6, 18, 31, 43, 56, 68, 81, 93},
    {6, 19, 33, 46, 61, 74, 88, 101},
    {7, 22, 37, 52, 67, 82, 97, 112},
    {8, 24, 41, 57, 74, 90, 107, 123},
    {9, 27, 45, 63, 82, 100, 118, 136},
    {10, 30, 50, 70, 90, 110, 130, 150},
    {11, 33, 55, 77, 99, 121, 143, 165},
    {12, 36, 60, 84, 109, 133, 157, 181},
    {13, 39, 66, 92, 120, 146, 173, 199},
    {14, 43, 73, 102, 132, 161, 191, 220},
    {16, 48, 81, 113, 146, 178, 211, 243},
    {17, 52, 88, 123, 160, 195, 231, 266},
    {19, 58, 97, 136, 176, 215, 254, 293},
    {21, 64, 107, 150, 194, 237, 280, 323},
    {23, 70, 118, 165, 213, 260, 308, 355},
    {26, 78, 130, 182, 235, 287, 339, 391},
    {28, 85, 143, 200, 258, 315, 373, 430},
    {31, 94, 157, 220, 284, 347, 410, 473},
    {34, 103, 173, 242, 313, 382, 452, 521},
    {38, 114, 191, 267, 345, 421, 498, 574},
    {42, 126, 210, 294, 379, 463, 547, 631},
    {46, 138, 231, 323, 417, 509, 602, 694},
    {51, 153, 255, 357, 459, 561, 663, 765},
    {56, 168, 280, 392, 505, 617, 729, 841},
    {61, 184, 308, 431, 555, 678, 802, 925},
    {68, 204, 340, 476, 612, 748, 884, 1020},
    {74, 223, 373, 522, 672, 821, 971, 1120},
    {82, 246, 411, 575, 740, 904, 1069, 1233},
    {90, 271, 452, 633, 814, 995, 1176, 1357},
    {99, 298, 497, 696, 895, 1094, 1293, 1492},
    {109, 328, 547, 766, 985, 1204, 1423, 1642},
    {120, 360, 601, 841, 1083, 1323, 1564, 1804},
    {132, 397, 662, 927, 1192, 1457, 1722, 1987},
    {145, 436, 728, 1019, 1311, 1602, 1894, 2185},
    {160, 480, 801, 1121, 1442, 1762, 2083, 2403},
    {176, 528, 881, 1233, 1587, 1939, 2292, 2644},
    {194, 582, 970, 1358, 1746, 2134, 2522, 2910},
    {213, 639, 1066, 1492, 1920, 2346, 2773, 3199},
    {234, 703, 1173, 1642, 2112, 2581, 3051, 3520},
    {258, 774, 1291, 1807, 2324, 2840, 3357, 3873},
    {284, 852, 1420, 1988, 2556, 3124, 3692, 4260},
    {312, 936, 1561, 2185, 2811, 3435, 4060, 4684},
    {343, 1030, 1717, 2404, 3092, 3779, 4466, 5153},
    {378, 1134, 1890, 2646, 3402, 4158, 4914, 5670},
    {415, 1246, 2078, 2909, 3742, 4573, 5405, 6236},
    {457, 1372, 2287, 3202, 4117, 5032, 5947, 6862},
    {503, 1509, 2516, 3522, 4529, 5535, 6542, 7548},
    {553, 1660, 2767, 3874, 4981, 6088, 7195, 8302},
    {608, 1825, 3043, 4260, 5479, 6696, 7914, 9131},
    {669, 2008, 3348, 4687, 6027, 7366, 8706, 10045},
    {736, 2209, 3683, 5156, 6630, 8103, 9577, 11050},
    {810, 2431, 4052, 5673, 7294, 8915, 10536, 12157},
    {891, 2674, 4457, 6240, 8023, 9806, 11589, 13372},
    {980, 2941, 4902, 6863, 8825, 10786, 12747, 14708},
    {1078, 3235, 5393, 7550, 9708, 11865, 14023, 16180},
    {1186, 3559, 5932, 8305, 10679, 13052, 15425, 17798},
    {1305, 3915, 6526, 9136, 11747, 14357, 16968, 19578},
    {1435, 4306, 7178, 10049, 12922, 15793, 18665, 21536},
    {1579, 4737, 7896, 11054, 14214, 17372, 20531, 23689},
    {1737, 5211, 8686, 12160, 15636, 19110, 22585, 26059},
    {1911, 5733, 9555, 13377, 17200, 21022, 24844, 28666},
    {2102, 6306, 10511, 14715, 18920, 23124, 27329, 31533},
    {2312, 6937, 11562, 16187, 20812, 25437, 30062, 34687},
    {2543, 7630, 12718, 17805, 22893, 27980, 33068, 38155},
    {2798, 8394, 13990, 19586, 25183, 30779, 36375, 41971},
    {3077, 9232, 15388, 21543, 27700, 33855, 40011, 46166},
    {3385, 10156, 16928, 23699, 30471, 37242, 44014, 50785},
    {3724, 11172, 18621, 26069, 33518, 40966, 48415, 55863},
    {4095, 12286, 20478, 28669, 36862, 45053, 53245, 61436},
};
static const int8_t sIndexDelta[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

#endif
