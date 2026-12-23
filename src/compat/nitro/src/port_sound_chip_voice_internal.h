/*
 * port_sound_chip_voice_internal.h: the channel voices: ADPCM state, channel start, the
 * frame-by-frame voice and the PCM cursor.
 *
 * Part of port_sound_chip.c's translation unit: include it from there only.
 * The mixing kernels cross these parts, so they stay one unit.
 */
#ifndef PORT_SOUND_CHIP_VOICE_INTERNAL_H
#define PORT_SOUND_CHIP_VOICE_INTERNAL_H

#include "port_sound_chip_internal.h"

static void adpcm_init(NitroSoundVoice *v, const uint8_t *source) {
    v->predictor = pcm16(source, 0);
    v->stepIndex = source[2] <= 88 ? source[2] : 88;
}

static void adpcm_step(NitroSoundVoice *v, uint8_t nibble) {
    int32_t step = sStep[v->stepIndex];
#ifdef HGSS_SND_ADPCM
    /* Branchless nibble decode: exact (shifts exact, multiply by 0/1
     * exact, additions associative mod 2^32 under -fwrapv). Nibble bits
     * are music data (~50/50, unpredicted as branches). Bit-identical
     * to the branched form (host differential proof). */
    int32_t change = (step >> 3) + (step >> 2) * (int32_t)(nibble & 1u) +
                     (step >> 1) * (int32_t)((nibble >> 1) & 1u) +
                     step * (int32_t)((nibble >> 2) & 1u);
#else
    int32_t change = step >> 3;
    if (nibble & 1u) {
        change += step >> 2;
    }
    if (nibble & 2u) {
        change += step >> 1;
    }
    if (nibble & 4u) {
        change += step;
    }
#endif
    v->predictor += (nibble & 8u) ? -change : change;
    v->predictor = saturate(v->predictor);
    v->stepIndex += sIndexDelta[nibble & 7u];
    if (v->stepIndex < 0) {
        v->stepIndex = 0;
    }
    if (v->stepIndex > 88) {
        v->stepIndex = 88;
    }
}

static int16_t adpcm_at(NitroSoundVoice *v, const uint8_t *source, uint32_t index) {
    uint32_t nibble = index - 1;
    uint8_t byte = source[4u + nibble / 2u];
    PROF_DECODE(v->adpcmClean);
    adpcm_step(v, (nibble & 1u) ? byte >> 4 : byte & 15u);
    return (int16_t)v->predictor;
}

static uint32_t total_samples(unsigned format, uint32_t bytes) {
    if (format == 0) {
        return bytes;
    }
    if (format == 1) {
        return bytes / 2u;
    }
    if (format == 2) {
        return bytes >= 4u ? 1u + (bytes - 4u) * 2u : 0u;
    }
    return 0;
}

static uint32_t loop_sample(unsigned format, uint32_t loopBytes) {
    if (format == 0) {
        return loopBytes;
    }
    if (format == 1) {
        return loopBytes / 2u;
    }
    return loopBytes >= 4u ? 1u + (loopBytes - 4u) * 2u : 0u;
}

static void disable_channel(unsigned base, NitroSoundVoice *voice) {
    STATS_EVENT(STATS_CHANNEL_OF(base), NITRO_SOUND_EV_END);
    put32(base + REG_CNT, reg32(base + REG_CNT) & 0x7fffffffu);
    voice->running = 0;
    voice->previousCtrl &= 0x7fffffffu;
}

static void restart_channel(NitroSoundVoice *voice, uint32_t ctrl, unsigned base) {
    const uint8_t *source = (const uint8_t *)(uintptr_t)reg32(base + REG_SAD);
    unsigned format = (ctrl >> 29) & 3u;
    STATS_EVENT(STATS_CHANNEL_OF(base), NITRO_SOUND_EV_START);
    voice->running = 1;
    voice->sampleIndex = 0;
    voice->phase = 0;
    voice->noise = 0x7fffu;
    voice->predictor = 0;
    voice->stepIndex = 0;
    voice->lastSample = 0;
    voice->loopSaved = 0;
    voice->adpcmClean = 0;
    if (format == 2u && source) {
        adpcm_init(voice, source);
        voice->adpcmClean = 1;
        voice->adpcmSource = (uint32_t)(uintptr_t)source;
    }
}

/*
 * One channel during one NitroSound_Mix call. Only the mixer itself changes
 * a channel's registers while it mixes (it switches a channel off at the end
 * of its sound), so they're read once per call, not once per sample, and the
 * sound's length, loop point and step are worked out once too. What comes
 * out is exactly what reading them every sample gave.
 */
typedef struct Channel {
    NitroSoundVoice *v;
    unsigned channel;
    unsigned base;
    unsigned format;
    unsigned repeat;
    uint32_t ctrl;
    uint32_t sourceAddr;
    const uint8_t *source;
    uint32_t nSamples;
    uint32_t loopAt;
    uint64_t step;
    int32_t volume;
    int32_t pan;
    unsigned shift;
    uint32_t endByte; /* the channel reads [sourceAddr, sourceAddr + endByte) */
    int dependent;    /* reads memory a capture writes: mixed frame by frame */
    int interpolate;  /* NitroSoundChip.interpolate, for a sampled sound */
#ifdef NITRO_SOUND_STATS
    int32_t *tap; /* the frame hook's samples for this channel, if set */
#endif
} Channel;

/* Between the sample before (a) and the sample now (b), as far along as
 * the playback cursor is (phase's fraction). */
static inline int32_t lerp(int32_t a, int32_t b, uint64_t phase) {
    return a + (int32_t)(((int64_t)(b - a) * (int64_t)(uint32_t)phase) >> 32);
}

static int32_t wave_sample(const Channel *c) {
    const NitroSoundVoice *v = c->v;

    switch (c->format) {
    case 0:
        return c->source ? (int32_t)pcm8(c->source, v->sampleIndex) * 256 : 0;
    case 1:
        return c->source ? pcm16(c->source, v->sampleIndex * 2u) : 0;
    case 2:
        return c->source ? v->predictor : 0;
    default:
        if (c->channel >= 14) {
            return (v->noise & 1u) ? -32767 : 32767;
        }
        if (c->channel < 8) {
            return 0;
        }
        /* Duty 7 is 0% high (GBATEK): silence, not a full-scale DC level. */
        if (((c->ctrl >> 24) & 7u) == 7u) {
            return 0;
        }
        return (v->sampleIndex & 7u) <= ((c->ctrl >> 24) & 7u) ? 32767 : -32767;
    }
}

/* The ADPCM decoder's state at the loop start, as it was when the sound
 * first got there; without one saved (or for other data), decoded again
 * from the start. */
static void adpcm_to_loop(NitroSoundVoice *v, const Channel *c) {
    uint32_t i;

    if (c->loopAt != 0 && v->loopSaved && v->loopSource == c->sourceAddr &&
        v->loopAt == c->loopAt) {
        v->predictor = v->loopPredictor;
        v->stepIndex = v->loopStepIndex;
        return;
    }
    adpcm_init(v, c->source);
    for (i = 1u; i <= c->loopAt; ++i) {
        (void)adpcm_at(v, c->source, i);
    }
    v->adpcmClean = 1;
    v->adpcmSource = c->sourceAddr;
    if (c->loopAt != 0) {
        v->loopSaved = 1;
        v->loopSource = c->sourceAddr;
        v->loopAt = c->loopAt;
        v->loopPredictor = v->predictor;
        v->loopStepIndex = v->stepIndex;
    }
}

static void advance_voice(const Channel *c) {
    NitroSoundVoice *v = c->v;

    if (c->format == 3u) {
        v->sampleIndex = (v->sampleIndex + 1u) & 7u;
        if (c->channel >= 14u) {
            unsigned carry = (v->noise ^ (v->noise >> 1u)) & 1u;
            v->noise = (uint16_t)((v->noise >> 1u) | (carry << 14u));
        }
        return;
    }
    if (!c->source || !c->nSamples) {
        disable_channel(c->base, v);
        return;
    }

    if (c->interpolate) {
        v->lastSample = wave_sample(c);
    }
    v->sampleIndex++;
    if (v->sampleIndex >= c->nSamples) {
        if (c->repeat != 1u || c->loopAt >= c->nSamples) {
            disable_channel(c->base, v);
            return;
        }
        STATS_EVENT(c->channel, NITRO_SOUND_EV_LOOP);
        v->sampleIndex = c->loopAt;
        if (c->format == 2u) {
            adpcm_to_loop(v, c);
        }
    } else if (c->format == 2u) {
        (void)adpcm_at(v, c->source, v->sampleIndex);
        if (v->sampleIndex == c->loopAt && v->adpcmClean) {
            v->loopSaved = 1;
            v->loopSource = c->sourceAddr;
            v->loopAt = c->loopAt;
            v->loopPredictor = v->predictor;
            v->loopStepIndex = v->stepIndex;
        }
    }
}

/* Read a channel's registers at the start of a mix; 0 if it's off. */
static int start_channel(NitroSoundChip *chip, unsigned channel, Channel *c) {
    NitroSoundVoice *v = &chip->voice[channel];
    unsigned base = CHANNEL_BASE(channel);
    uint32_t ctrl = reg32(base);
    uint32_t period, startByte, endByte, shift;

    if (!(ctrl & 0x80000000u)) {
        if (v->running) {
            STATS_EVENT(channel, NITRO_SOUND_EV_KILL);
        }
        v->running = 0;
        v->previousCtrl = ctrl;
        return 0;
    }
    int restarted = !v->running || !(v->previousCtrl & 0x80000000u);

    if (restarted) {
        restart_channel(v, ctrl, base);
    }
    v->previousCtrl = ctrl;

    c->v = v;
    c->channel = channel;
    c->base = base;
    c->ctrl = ctrl;
    c->format = (ctrl >> 29) & 3u;
    c->repeat = (ctrl >> 27) & 3u;
    c->sourceAddr = reg32(base + REG_SAD);
    c->source = (const uint8_t *)(uintptr_t)c->sourceAddr;
    if (v->adpcmClean && v->adpcmSource != c->sourceAddr) {
        /* The data changed under a sound playing on: its decoder state no
         * longer comes from this data alone; don't keep it for the loop. */
        v->adpcmClean = 0;
    }
    startByte = (uint32_t)reg16(base + REG_LOOP) * 4u;
    endByte = startByte + (reg32(base + REG_LENGTH) & 0x3fffffu) * 4u;
    c->endByte = endByte;
#ifndef HGSS_PROFILE_OFF
    if (restarted && c->format == 2u && c->sourceAddr != 0u) {
        prof_note_keyon(c->sourceAddr, endByte);
    }
#else
    (void)restarted;
#endif
    c->dependent = 0;
    c->nSamples = total_samples(c->format, endByte);
    c->loopAt = loop_sample(c->format, startByte);
    c->volume = (int32_t)(ctrl & 127u);
    c->pan = (int32_t)((ctrl >> 16) & 127u);
    shift = (ctrl >> 8) & 3u;
    c->shift = shift == 3u ? 4u : shift;
    c->interpolate = chip->interpolate && c->format != 3u;

    /* The step only changes with the timer: no 64-bit division (slow on
     * the 3DS's CPU, which has no divide instruction) for every sample. */
    period = 0x10000u - reg16(base + REG_TIMER);
    if (v->stepPeriod != period || v->stepRate != chip->outputRate) {
        v->stepPeriod = period;
        v->stepRate = chip->outputRate;
        v->step = (SOUND_CLOCK << 32) / ((uint64_t)period * chip->outputRate);
    }
    c->step = v->step;
    return 1;
}

/* One sample of a running channel: adds it to the mix, returns it. */
static int32_t voice_mix(Channel *c, int32_t *left, int32_t *right) {
    NitroSoundVoice *v = c->v;
    int32_t sample = wave_sample(c);
    int32_t scaled;
    unsigned guard = 0;

    if (c->interpolate) {
        sample = lerp(v->lastSample, sample, v->phase);
    }
    scaled = (sample * c->volume) / 127;

    scaled >>= c->shift;
    *left += (scaled * (127 - c->pan)) / 127;
    *right += (scaled * c->pan) / 127;

    v->phase += c->step;
    while (v->phase >= PHASE_ONE && v->running && guard++ < 2048u) {
        v->phase -= PHASE_ONE;
        advance_voice(c);
    }
    return scaled;
}

/*
 * One output frame's advance for PCM8/PCM16: the source index moves on by
 * every whole step the phase crossed and, when interpolating, last becomes
 * the sample it left behind. Returns 0 if the sound ended (advance_voice
 * has written its state back already), 1 if the block goes on. This is the
 * phase loop the PCM branch used to hold inline, split out so the silent
 * and pan-specialised loops all move the cursor in exactly one way.
 */
static inline int pcm_advance(Channel *c, uint64_t *phase, uint32_t *index, int32_t *last,
                              int pcm16bit, int interpolate, uint32_t nSamples) {
    const uint8_t *source = c->source;
    uint32_t advances = (uint32_t)(*phase >> 32);

    /* As voice_mix's loop: one source sample per whole step, at most 2048
     * per frame. */
    if (advances > 2048u) {
        advances = 2048u;
    }
    while (advances--) {
        *phase -= PHASE_ONE;
        if (*index + 1u < nSamples) {
            if (interpolate) {
                *last = pcm16bit ? pcm16(source, *index * 2u) : (int32_t)pcm8(source, *index) * 256;
            }
            ++*index;
            continue;
        }
        /* The end: what advance_voice does, with the state written back
         * first. */
        c->v->sampleIndex = *index;
        c->v->phase = *phase;
        advance_voice(c);
        if (!c->v->running) {
            return 0;
        }
        *index = c->v->sampleIndex;
        *last = c->v->lastSample;
    }
    return 1;
}

#endif
