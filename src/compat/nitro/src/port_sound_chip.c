/*
 * Software model of the DS sound hardware.
 * Only this file owns the playback cursor; the original ARM7 driver writes
 * its control/timer/source registers. All public operations are plain C99.
 *
 * The ARM7 audio service serializes register access with mixing. Registers
 * retain the DS layout so SDK ARM7 snd_channel.c/snd_capture.c can run
 * without modification to their command logic.
 *
 * This file holds the chip's public operations. The rest of the unit is in
 * the parts below, one include chain in definition order.
 */
#include <nitro_port_sound_chip.h>

volatile uint8_t NitroPort_SoundRegisters[NITRO_SOUND_REG_SIZE];

#include "port_sound_chip_internal.h"
#include "port_sound_chip_voice_internal.h"
#include "port_sound_chip_adpcm_internal.h"
#include "port_sound_chip_cache_internal.h"
#include "port_sound_chip_mix_internal.h"
#include "port_sound_chip_output_internal.h"

void NitroSound_Reset(NitroSoundChip *chip, uint32_t outputRate) {
    if (!chip) {
        return;
    }
    memset(chip, 0, sizeof(*chip));
    memset((void *)NitroPort_SoundRegisters, 0, sizeof(NitroPort_SoundRegisters));
    chip->outputRate = outputRate ? outputRate : NITRO_SOUND_RATE;
#ifndef NITRO_SOUND_NO_ADPCM_CACHE
    cache_reset();
#endif
    put8(0x500u, 127u);
    put8(0x501u, 128u);
}

void NitroSound_KeyOn(NitroSoundChip *chip, unsigned channel) {
    if (!chip || channel >= NITRO_SOUND_CHANNEL_COUNT) {
        return;
    }
    if (!(reg8(CHANNEL_BASE(channel) + 3u) & 0x80u)) {
        /* The next mix starts it again (start_channel). */
        chip->voice[channel].running = 0;
    }
}

/* COUNT-HEAVY profile: cumulative counters so one device run can name the
 * mixer's cost (per-sample format decode vs the capture/reverb path, with
 * the sequencer split off in port_snd.c). Counters only; no mixing math
 * touched. The mixer runs under the audio lock on one thread (tests are
 * single-threaded), so plain integers, no atomics. port_snd.c reads these
 * for its [sndprof] line via NitroSound_MixProfile below. */
static uint64_t sProfMixCalls;  /* NitroSound_Mix calls that mixed (past the guard) */
static uint64_t sProfMixFrames; /* output frames, summed over those calls */
static uint64_t sProfActiveCh;  /* active channels, summed over calls (mean: / calls) */
static uint64_t
    sProfFormatCh[4]; /* active channels by sample format: 0 PCM8, 1 PCM16, 2 ADPCM, 3 PSG/noise */
static uint64_t sProfCapturing;   /* capture instances running, summed over calls (0-2 each) */
static uint64_t sProfDependentCh; /* channels reading a capture buffer, summed over calls */

void NitroSound_Mix(NitroSoundChip *chip, int16_t *stereo, size_t frames) {
    Channel channels[NITRO_SOUND_CHANNEL_COUNT];
    unsigned count = 0, channel, k;
    unsigned control;
    int32_t masterVolume;
    int capturing, bypass1, bypass3, ordinary;
    unsigned outShift;
    CaptureRun captureRun[2];
    unsigned leftFrom, rightFrom;
    size_t i;
    uint64_t stageStart = 0u;
#ifndef HGSS_PROFILE_OFF
    uint64_t callStart = 0u;
#endif
#ifdef NITRO_SOUND_STATS
    int32_t tapBuf[NITRO_SOUND_CHANNEL_COUNT][MIX_BLOCK];
#endif

    if (!chip || !stereo || !chip->outputRate || frames == 0) {
        return;
    }
#ifndef HGSS_PROFILE_OFF
    if (sProfClock && sProfCountdown-- == 0u) {
        sProfCountdown = PROF_SAMPLE_PERIOD - 1u;
        sProfTiming = 1;
    }
    callStart = PROF_NOW();
    stageStart = callStart;
#endif
    for (channel = 0; channel < NITRO_SOUND_CHANNEL_COUNT; ++channel) {
        if (start_channel(chip, channel, &channels[count])) {
            ++count;
        }
    }
#ifndef HGSS_PROFILE_OFF
    sProfMixCalls += 1u;
    sProfMixFrames += (uint64_t)frames;
    sProfActiveCh += (uint64_t)count;
    for (k = 0; k < count; ++k) {
        sProfFormatCh[channels[k].format] += 1u;
    }
#endif
#ifdef NITRO_SOUND_STATS
    for (k = 0; k < count; ++k) {
        channels[k].tap = tapBuf[channels[k].channel];
    }
#endif
    /* SOUNDCNT (0x500): bits 0-6 master volume, 8-9 / 10-11 what the left /
     * right output plays (the mixer, channel 1, channel 3 or both), 12 / 13
     * channel 1 / 3 kept out of the mixer, 15 on. */
    control = reg8(0x501u);
    masterVolume = (int32_t)(reg8(0x500u) & 127u);
    leftFrom = control & 3u;
    rightFrom = (control >> 2) & 3u;
    bypass1 = (control & 0x10u) != 0;
    bypass3 = (control & 0x20u) != 0;
    capturing = ((reg8(0x508u) | reg8(0x509u)) & 128u) || chip->capture[0].running ||
                chip->capture[1].running;
#ifndef HGSS_PROFILE_OFF
    for (channel = 0; channel < 2u; ++channel) {
        if ((reg8(0x508u + channel) & 128u) || chip->capture[channel].running) {
            sProfCapturing += 1u;
        }
    }
#endif
    outShift = chip->outputShift > 4u ? 4u : chip->outputShift;
    /*
     * Ordinary routing: no capture, channels 1 and 3 in the mixer, both
     * outputs from the mixer. Then every channel adds into one stereo pair
     * of arrays and the output stage reads it directly: the channel 1/3
     * arrays, their clears and the per-frame routing are not needed
     * (chatlog11 pass 2). Integer sums do not depend on their order (they
     * wrap under -fwrapv), so the result is the general path's exactly.
     * Every HGSS sound log so far mixes this way (cap_inst 0 in [sndprof]).
     */
    ordinary = !capturing && !bypass1 && !bypass3 && leftFrom == 0 && rightFrom == 0;
#ifdef NITRO_SOUND_STATS
    ordinary = 0; /* the frame hook lives in the general path */
#endif
    if (capturing) {
        capture_prepare(chip, 0, &captureRun[0]);
        capture_prepare(chip, 1, &captureRun[1]);
    }

    if (capturing) {
        /* A channel that reads a capture's buffer (reverb plays the
         * recorded mix back on channels 1 and 3) depends on what the
         * capture writes frame by frame: those are mixed frame by frame,
         * in their place before the capture. The others don't depend on
         * anything in the mix and go a block at a time like the rest. */
        unsigned slot;
        for (slot = 0; slot < 2; ++slot) {
            uint32_t dst = reg32(0x510u + slot * 8u);
            uint32_t size = (uint32_t)reg16(0x514u + slot * 8u) * 4u;
            if (!dst || !size) {
                continue;
            }
            for (k = 0; k < count; ++k) {
                Channel *c = &channels[k];
                if (c->format == 3u || !c->source) {
                    continue;
                }
                if (c->sourceAddr < dst + size && dst < c->sourceAddr + c->endByte) {
                    c->dependent = 1;
#ifndef HGSS_PROFILE_OFF
                    sProfDependentCh += 1u;
#endif
                }
            }
        }
    }
    PROF_ADD(NITRO_SOUND_STAGE_SETUP, stageStart);
    {
        /* Channel by channel, a block of frames at a time. */
        enum { BLOCK = MIX_BLOCK };
        size_t at;

#ifndef NITRO_SOUND_EXACT_MIX
        for (at = 0; at < frames && ordinary; at += BLOCK) {
            int32_t mix[2u * BLOCK] __attribute__((aligned(8)));
            const size_t n = frames - at < BLOCK ? frames - at : BLOCK;

            stageStart = PROF_NOW();
            memset(mix, 0, 2u * n * sizeof(int32_t));
            PROF_ADD(NITRO_SOUND_STAGE_CLEAR, stageStart);
            stageStart = PROF_NOW();
            for (k = 0; k < count; ++k) {
                Channel *c = &channels[k];

                if (c->v->running) {
                    mix_ordinary(c, mix, n);
                }
            }
            PROF_ADD(NITRO_SOUND_STAGE_CHANNELS, stageStart);
            stageStart = PROF_NOW();
            if (control & 128u) {
                output_ordinary(stereo + 2u * at, mix, n, masterVolume, outShift);
            } else {
                memset(stereo + 2u * at, 0, n * 4u);
            }
            PROF_ADD(NITRO_SOUND_STAGE_OUTPUT, stageStart);
        }
#else
        /* A/B and tests: the ordinary path with a division per step. */
        for (at = 0; at < frames && ordinary; at += BLOCK) {
            int32_t mixL[BLOCK], mixR[BLOCK];
            const size_t n = frames - at < BLOCK ? frames - at : BLOCK;

            stageStart = PROF_NOW();
            memset(mixL, 0, n * sizeof(int32_t));
            memset(mixR, 0, n * sizeof(int32_t));
            PROF_ADD(NITRO_SOUND_STAGE_CLEAR, stageStart);
            stageStart = PROF_NOW();
            for (k = 0; k < count; ++k) {
                Channel *c = &channels[k];

                if (c->v->running) {
                    mix_block(c, mixL, mixR, NULL, n);
                }
            }
            PROF_ADD(NITRO_SOUND_STAGE_CHANNELS, stageStart);
            stageStart = PROF_NOW();
            if (control & 128u) {
                output_block(stereo + 2u * at, mixL, mixR, n, masterVolume, outShift);
            } else {
                memset(stereo + 2u * at, 0, n * 4u);
            }
            PROF_ADD(NITRO_SOUND_STAGE_OUTPUT, stageStart);
        }
#endif
        for (at = 0; at < frames && !ordinary; at += BLOCK) {
            int32_t mixL[BLOCK], mixR[BLOCK], ch1L[BLOCK], ch1R[BLOCK], ch3L[BLOCK], ch3R[BLOCK];
            int32_t value0[BLOCK], value2[BLOCK]; /* channels 0 and 2, for captures */
            size_t n = frames - at < BLOCK ? frames - at : BLOCK;

            stageStart = PROF_NOW();
            memset(mixL, 0, n * sizeof(int32_t));
            memset(mixR, 0, n * sizeof(int32_t));
            memset(ch1L, 0, n * sizeof(int32_t));
            memset(ch1R, 0, n * sizeof(int32_t));
            memset(ch3L, 0, n * sizeof(int32_t));
            memset(ch3R, 0, n * sizeof(int32_t));
            if (capturing) {
                memset(value0, 0, n * sizeof(int32_t));
                memset(value2, 0, n * sizeof(int32_t));
            }
#ifdef NITRO_SOUND_STATS
            for (channel = 0; channel < NITRO_SOUND_CHANNEL_COUNT; ++channel) {
                for (i = 0; i < MIX_BLOCK; ++i) {
                    tapBuf[channel][i] = NITRO_SOUND_TAP_OFF;
                }
            }
#endif
            PROF_ADD(NITRO_SOUND_STAGE_CLEAR, stageStart);
            stageStart = PROF_NOW();
            for (k = 0; k < count; ++k) {
                Channel *c = &channels[k];

                if (!c->v->running || c->dependent) {
                    continue;
                }
                if (c->channel == 1) {
                    mix_block(c, ch1L, ch1R, NULL, n);
                } else if (c->channel == 3) {
                    mix_block(c, ch3L, ch3R, NULL, n);
                } else {
                    mix_block(c, mixL, mixR,
                              !capturing        ? NULL
                              : c->channel == 0 ? value0
                              : c->channel == 2 ? value2
                                                : NULL,
                              n);
                }
            }
            PROF_ADD(NITRO_SOUND_STAGE_CHANNELS, stageStart);
            stageStart = PROF_NOW();
            for (i = 0; i < n; ++i) {
                int32_t outputL = 0, outputR = 0;
#ifdef NITRO_SOUND_STATS
                int32_t preL = 0, preR = 0;
#endif

                if (capturing) {
                    for (k = 0; k < count; ++k) {
                        Channel *c = &channels[k];
                        int32_t value;

                        if (!c->dependent || !c->v->running) {
                            continue;
                        }
                        if (c->channel == 1) {
                            value = voice_mix(c, &ch1L[i], &ch1R[i]);
                            STATS_TAP(c, i, value);
                        } else if (c->channel == 3) {
                            value = voice_mix(c, &ch3L[i], &ch3R[i]);
                            STATS_TAP(c, i, value);
                        } else {
                            value = voice_mix(c, &mixL[i], &mixR[i]);
                            STATS_TAP(c, i, value);
                            if (c->channel == 0) {
                                value0[i] = value;
                            }
                            if (c->channel == 2) {
                                value2[i] = value;
                            }
                        }
                    }
                }
                if (!bypass1) {
                    mixL[i] += ch1L[i];
                    mixR[i] += ch1R[i];
                }
                if (!bypass3) {
                    mixL[i] += ch3L[i];
                    mixR[i] += ch3R[i];
                }
                if (capturing) {
                    capture_frame(&captureRun[0], captureRun[0].fromChannel ? value0[i] : mixL[i]);
                    capture_frame(&captureRun[1], captureRun[1].fromChannel ? value2[i] : mixR[i]);
                }
                if (control & 128u) {
                    int32_t left = leftFrom == 0   ? mixL[i]
                                   : leftFrom == 1 ? ch1L[i]
                                   : leftFrom == 2 ? ch3L[i]
                                                   : ch1L[i] + ch3L[i];
                    int32_t right = rightFrom == 0   ? mixR[i]
                                    : rightFrom == 1 ? ch1R[i]
                                    : rightFrom == 2 ? ch3R[i]
                                                     : ch1R[i] + ch3R[i];

                    outputL = (left * masterVolume) / 127;
                    outputR = (right * masterVolume) / 127;
#ifdef NITRO_SOUND_STATS
                    preL = outputL;
                    preR = outputR;
#endif
                    /* Headroom before the 16-bit saturation, not after it:
                     * attenuating a flat-topped sample just halves the flat
                     * top, leaving the clipping distortion in the waveform.
                     * See outputShift in nitro_port_sound_chip.h. */
                    outputL >>= outShift;
                    outputR >>= outShift;
                }
                stereo[2u * (at + i)] = saturate(outputL);
                stereo[2u * (at + i) + 1u] = saturate(outputR);
#ifdef NITRO_SOUND_STATS
                if (sFrameFn) {
                    unsigned ch;
                    sFrame.index = sFrameIndex++;
                    sFrame.preL = preL;
                    sFrame.preR = preR;
                    sFrame.postL = outputL;
                    sFrame.postR = outputR;
                    for (ch = 0; ch < NITRO_SOUND_CHANNEL_COUNT; ++ch) {
                        sFrame.tap[ch] = NITRO_SOUND_TAP_OFF;
                    }
                    for (k = 0; k < count; ++k) {
                        const Channel *c = &channels[k];
                        sFrame.tap[c->channel] = c->tap[i];
                        sFrame.format[c->channel] = (uint8_t)c->format;
                        sFrame.volume[c->channel] = (uint8_t)c->volume;
                        sFrame.shift[c->channel] = (uint8_t)c->shift;
                    }
                    sFrameFn(sFrameArg, &sFrame);
                    memset(sFrame.event, 0, sizeof(sFrame.event));
                }
#endif
            }
            PROF_ADD(NITRO_SOUND_STAGE_OUTPUT, stageStart);
        }
    }
    /* Channels that ended: as reading their (now off) registers left them. */
    for (k = 0; k < count; ++k) {
        if (!channels[k].v->running) {
            channels[k].v->previousCtrl = reg32(channels[k].base);
        }
    }
#ifndef HGSS_PROFILE_OFF
    if (sProfTiming) {
        PROF_ADD(NITRO_SOUND_STAGE_TOTAL, callStart);
        sProfSampledCalls += 1u;
        sProfSampledFrames += (uint64_t)frames;
        sProfSampledChannelFrames += (uint64_t)frames * count;
        sProfTiming = 0;
    }
#endif
}

/* Cumulative profile counters for port_snd.c's [sndprof] line (declared
 * there, not in the shared header, so no header changes). formatCh takes
 * 4 entries, one per sample format (see sProfFormatCh). */
void NitroSound_MixProfile(uint64_t *calls, uint64_t *frames, uint64_t *activeCh,
                           uint64_t formatCh[4], uint64_t *capturing, uint64_t *dependentCh) {
    unsigned i;
    if (calls) {
        *calls = sProfMixCalls;
    }
    if (frames) {
        *frames = sProfMixFrames;
    }
    if (activeCh) {
        *activeCh = sProfActiveCh;
    }
    if (formatCh) {
        for (i = 0; i < 4u; ++i) {
            formatCh[i] = sProfFormatCh[i];
        }
    }
    if (capturing) {
        *capturing = sProfCapturing;
    }
    if (dependentCh) {
        *dependentCh = sProfDependentCh;
    }
}

#ifndef HGSS_PROFILE_OFF
void NitroSound_SetProfileClock(uint64_t (*now)(void)) {
    sProfClock = now;
    sProfCountdown = 0;
}

void NitroSound_StageProfile(NitroSoundStageProfile *out) {
    unsigned i;

    memset(out, 0, sizeof(*out));
    for (i = 0; i < NITRO_SOUND_STAGE_COUNT; ++i) {
        out->stageTicks[i] = sProfStage[i];
    }
    out->sampledCalls = sProfSampledCalls;
    out->sampledFrames = sProfSampledFrames;
    out->sampledChannelFrames = sProfSampledChannelFrames;
    out->decoded = sProfDecoded;
    out->decodedClean = sProfDecodedClean;
    out->keyOns = sProfKeyOns;
    out->sources = sProfSources;
    out->sourceBytes = sProfSourceTotalBytes;
    out->sourceOverflow = sProfSourceOverflow;
#ifndef NITRO_SOUND_NO_ADPCM_CACHE
    out->cacheHitBlocks = sCacheHitBlocks;
    out->cacheMissBlocks = sCacheMissBlocks;
    out->cacheFilled = sCacheFilled;
    out->cacheEvicted = sCacheEvicted;
    out->cacheInvalidated = sCacheInvalidated;
    out->cacheBytes = sCacheTail;
#endif
#ifdef NITRO_SOUND_ADPCM_VERIFY
    out->cacheVerifyMismatches = NitroSound_AdpcmVerifyMismatches;
#endif
}

void NitroSound_ResetSourceWindow(void) {
    memset(sProfSourceAddr, 0, sizeof(sProfSourceAddr));
    memset(sProfSourceBytes, 0, sizeof(sProfSourceBytes));
    sProfSources = 0;
    sProfSourceTotalBytes = 0;
    sProfSourceOverflow = 0;
}
#endif

#ifdef NITRO_SOUND_STATS
void NitroSound_SetFrameHook(NitroSoundFrameFn fn, void *arg) {
    sFrameFn = fn;
    sFrameArg = arg;
    sFrameIndex = 0;
    memset(&sFrame, 0, sizeof(sFrame));
}
#endif
