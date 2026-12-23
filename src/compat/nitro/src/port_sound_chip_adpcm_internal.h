/*
 * port_sound_chip_adpcm_internal.h: the ADPCM block renderer and run decoder.
 *
 * Part of port_sound_chip.c's translation unit: include it from there only.
 * The mixing kernels cross these parts, so they stay one unit.
 */
#ifndef PORT_SOUND_CHIP_ADPCM_INTERNAL_H
#define PORT_SOUND_CHIP_ADPCM_INTERNAL_H

#include "port_sound_chip_voice_internal.h"

/*
 * ADPCM is the mixer's hot path on the Old 3DS: in o3ds-log-1 the mixer
 * took 23-30% of the application core in every window, about 170 cycles
 * per channel and output frame, and 99% of the active channels were ADPCM.
 * The one-pass loop kept more values live than the ARM11 has registers and
 * spilled its output pointers and 64-bit phase to the stack every frame
 * (coffeepot cpu-optimization: look for sp-relative spills in hot loops).
 * It is split in two passes instead: adpcm_render decodes and resamples
 * into a local buffer, mix_scaled applies volume, shift and pan.
 *
 * The phase is kept as its 32-bit fraction. That is exact when the whole
 * part is 0 at the start of the block (each frame's whole steps are
 * consumed before the next frame) and a frame's step is under 2,048
 * samples (so the per-frame cap never applies; the largest step, timer
 * period 1 at 32,768 Hz, is 511). mix_block checks both and otherwise
 * mixes frame by frame. Output is bit-identical to the one-pass loop.
 */

/*
 * saturate() for the render loop. ARMv6 SSAT clamps in the pipeline's
 * saturate stage (coffeepot cpu-optimization: ARM11 pipeline, ARMv6
 * instructions); GCC's compare form needed both limits from the literal
 * pool on every sample. Same result: signed 16-bit saturation.
 */
static inline int32_t sat16(int32_t value) {
#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 6
    int32_t result;

    __asm__("ssat %0, #16, %1" : "=r"(result) : "r"(value));
    return result;
#else
    return saturate(value);
#endif
}

/* Samples (before volume) for up to frames frames; returns how many frames
 * the channel played (fewer if its sound ended). subStep: the caller knows
 * the step is under one sample per frame (stepWhole 0), so a frame decodes
 * at most one sample; a constant there frees registers in the loop. */
static inline __attribute__((always_inline)) size_t adpcm_render_frames(Channel *c, int32_t *out,
                                                                        size_t frames,
                                                                        const int interpolate,
                                                                        const int subStep) {
    NitroSoundVoice *v = c->v;
    const uint8_t *source = c->source;
    const uint32_t nSamples = c->nSamples;
    const uint32_t loopAt = c->loopAt;
    /* index is at least 1 where it is compared, so 0 never matches: the
     * clean-loop check in one compare. */
    uint32_t loopMark = v->adpcmClean ? loopAt : 0u;
    const uint32_t stepWhole = subStep ? 0u : (uint32_t)(c->step >> 32);
    const uint32_t stepFrac = (uint32_t)c->step;
    uint32_t frac = (uint32_t)v->phase;
    uint32_t index = v->sampleIndex;
    int32_t predictor = v->predictor;
    int32_t stepIndex = v->stepIndex;
    int32_t last = v->lastSample;
    size_t i;

    for (i = 0; i < frames; ++i) {
        const uint32_t next = frac + stepFrac;
        uint32_t advances = stepWhole + (next < frac ? 1u : 0u);

        out[i] = interpolate ? lerp(last, predictor, frac) : predictor;
        frac = next;
        while (advances != 0u) {
            --advances;
            index++;
            if (index >= nSamples) {
                /* The end: what advance_voice does, with the state written
                 * back first (the phase still holding the whole steps not
                 * yet taken, as the 64-bit loop left it). */
                v->sampleIndex = index - 1u;
                v->predictor = predictor;
                v->stepIndex = stepIndex;
                v->phase = ((uint64_t)advances << 32) | frac;
                v->lastSample = last;
                advance_voice(c);
                if (!v->running) {
                    return i + 1u;
                }
                index = v->sampleIndex;
                predictor = v->predictor;
                stepIndex = v->stepIndex;
                last = v->lastSample;
                loopMark = v->adpcmClean ? loopAt : 0u;
                continue;
            }
            {
                const uint32_t nibble = index - 1u;
                const uint8_t byte = source[4u + nibble / 2u];
                const unsigned code = (nibble & 1u) ? byte >> 4 : byte & 15u;
                const int32_t change = sAdpcmDelta[stepIndex][code & 7u];
                PROF_DECODE(v->adpcmClean);
                last = predictor;
                predictor += (code & 8u) ? -change : change;
                predictor = sat16(predictor);
                stepIndex += sIndexDelta[code & 7u];
                if (stepIndex < 0) {
                    stepIndex = 0;
                }
                if (stepIndex > 88) {
                    stepIndex = 88;
                }
                if (index == loopMark) {
                    v->loopSaved = 1;
                    v->loopSource = c->sourceAddr;
                    v->loopAt = loopAt;
                    v->loopPredictor = predictor;
                    v->loopStepIndex = stepIndex;
                }
            }
        }
    }
    v->sampleIndex = index;
    v->predictor = predictor;
    v->stepIndex = stepIndex;
    v->phase = frac;
    v->lastSample = last;
    return frames;
}

/* The frame-by-frame renderer for blocks the run renderer leaves (a sound
 * ending, a run longer than its buffer): rare, so out of line. */
static __attribute__((noinline, cold)) size_t adpcm_render_exact(Channel *c, int32_t *out,
                                                                 size_t frames) {
    if (c->interpolate) {
        if ((c->step >> 32) == 0u) {
            return adpcm_render_frames(c, out, frames, 1, 1);
        }
        return adpcm_render_frames(c, out, frames, 1, 0);
    }
    return adpcm_render_frames(c, out, frames, 0, 0);
}

/*
 * The played stream of an ADPCM channel: the samples its cursor stands on,
 * one after another, loop wraps included. A block of frames moves the cursor
 * by a known number of source samples, count = (phase + frames * step) >> 32,
 * so they can be decoded first in a loop that does nothing else, and each
 * frame then picks its sample from that run by its phase (chatlog11 pass 3;
 * coffeepot ctr/engineering/cpu-optimization.md: a compact loop per kind of
 * work instead of one loop interleaving both, which spilled registers to the
 * stack every frame).
 *
 * run[0] is the sample before the current one (the interpolator's "last"),
 * run[1] the current one, run[1 + k] the one after k advances. Output and
 * voice state are exactly adpcm_render_frames': the same nibbles decoded in
 * the same order, wraps through adpcm_to_loop, the loop state saved at the
 * same index. A run that would end the sound, or is longer than the buffer,
 * is left to adpcm_render_frames.
 */
#define RUN_MAX (2u * MIX_BLOCK + 2u)

/*
 * Decodes count consecutive nibbles from nibble first on (nibble k makes
 * source sample k + 1) into out, carrying the decoder state. Nothing else
 * happens in the loop, so its state stays in registers.
 */
static inline __attribute__((always_inline)) void
adpcm_decode_span(const uint8_t *source, uint32_t first, uint32_t count, int16_t *out,
                  int32_t *predictorInOut, int32_t *stepIndexInOut) {
    const uint8_t *bytes = source + 4u;
    const uint16_t(*const delta)[8] = sAdpcmDelta;
    const int8_t *const indexDelta = sIndexDelta;
    int32_t predictor = *predictorInOut;
    int32_t stepIndex = *stepIndexInOut;
    uint32_t nibble = first;
    int16_t *const end = out + count;

    while (out != end) {
        const uint32_t byte = bytes[nibble >> 1];
        const uint32_t code = (nibble & 1u) ? byte >> 4 : byte & 15u;
        const int32_t change = delta[stepIndex][code & 7u];

        predictor += (code & 8u) ? -change : change;
        predictor = sat16(predictor);
        stepIndex += indexDelta[code & 7u];
        stepIndex = stepIndex < 0 ? 0 : stepIndex;
        stepIndex = stepIndex > 88 ? 88 : stepIndex;
        *out++ = (int16_t)predictor;
        ++nibble;
    }
    *predictorInOut = predictor;
    *stepIndexInOut = stepIndex;
}

/* Decodes count advances into run[2 .. count + 1]; 0 if the sound would end
 * in them (nothing is changed then). Spans run up to the next wrap or the
 * loop start (where the loop state is saved, as adpcm_render_frames does). */
static int adpcm_decode_run(Channel *c, int16_t *run, uint32_t count) {
    NitroSoundVoice *v = c->v;
    const uint32_t nSamples = c->nSamples;
    const uint32_t loopAt = c->loopAt;
    const int loops = c->repeat == 1u && loopAt < nSamples;
    uint32_t index = v->sampleIndex;
    uint32_t loopMark = v->adpcmClean ? loopAt : 0u;
    int32_t predictor = v->predictor;
    int32_t stepIndex = v->stepIndex;
    uint32_t done = 0;

    /* (index can be past the end if the length register shrank under a
     * playing sound: the first advance then ends or wraps it.) */
    if (!loops && (index >= nSamples || count >= nSamples - index)) {
        return 0;
    }
    run[0] = (int16_t)v->lastSample;
    run[1] = (int16_t)predictor;
    while (done < count) {
        uint32_t span;

        if (index + 1u >= nSamples) {
            /* The wrap: advance_voice's loop branch. */
            STATS_EVENT(c->channel, NITRO_SOUND_EV_LOOP);
            index = loopAt;
            v->sampleIndex = index;
            v->predictor = predictor;
            v->stepIndex = stepIndex;
            adpcm_to_loop(v, c);
            predictor = v->predictor;
            stepIndex = v->stepIndex;
            loopMark = v->adpcmClean ? loopAt : 0u;
            run[2u + done] = (int16_t)predictor;
            ++done;
            continue;
        }
        span = nSamples - 1u - index;
        if (span > count - done) {
            span = count - done;
        }
        if (loopMark > index && loopMark - index < span) {
            span = loopMark - index;
        }
#ifndef HGSS_PROFILE_OFF
        sProfDecoded += span;
        sProfDecodedClean += v->adpcmClean ? span : 0u;
#endif
        adpcm_decode_span(c->source, index, span, run + 2u + done, &predictor, &stepIndex);
        index += span;
        done += span;
        if (index == loopMark) {
            v->loopSaved = 1;
            v->loopSource = c->sourceAddr;
            v->loopAt = loopAt;
            v->loopPredictor = predictor;
            v->loopStepIndex = stepIndex;
        }
    }
    v->sampleIndex = index;
    v->predictor = predictor;
    v->stepIndex = stepIndex;
    return 1;
}

#endif
