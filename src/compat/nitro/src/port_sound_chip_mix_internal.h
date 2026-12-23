/*
 * port_sound_chip_mix_internal.h: the block mixing kernels.
 *
 * Part of port_sound_chip.c's translation unit: include it from there only.
 * The mixing kernels cross these parts, so they stay one unit.
 */
#ifndef PORT_SOUND_CHIP_MIX_INTERNAL_H
#define PORT_SOUND_CHIP_MIX_INTERNAL_H

#include "port_sound_chip_cache_internal.h"

/* Each frame's sample from the run by its phase. lastSample: the sample
 * before the cursor's, as the interpolating decoder leaves it (unread
 * without interpolation). */
static inline __attribute__((always_inline)) void adpcm_resample(Channel *c, const int16_t *run,
                                                                 uint32_t count, int32_t *out,
                                                                 size_t frames,
                                                                 const int interpolate) {
    NitroSoundVoice *v = c->v;
    const uint32_t stepWhole = (uint32_t)(c->step >> 32);
    const uint32_t stepFrac = (uint32_t)c->step;
    uint32_t frac = (uint32_t)v->phase;
    const int16_t *at = run;
    size_t i;

    for (i = 0; i < frames; ++i) {
        const uint32_t next = frac + stepFrac;

        out[i] = interpolate ? lerp(at[0], at[1], frac) : at[1];
        at += stepWhole + (next < frac ? 1u : 0u);
        frac = next;
    }
    v->phase = frac;
    v->lastSample = run[count];
}

/* The block's run from the cache when it can serve it, else decoded. */
static int adpcm_run(Channel *c, int16_t *run, uint32_t count) {
#ifndef NITRO_SOUND_NO_ADPCM_CACHE
#ifdef NITRO_SOUND_ADPCM_VERIFY
    NitroSoundVoice before = *c->v;
#endif
    if (adpcm_cached_run(c, run, count)) {
#ifdef NITRO_SOUND_ADPCM_VERIFY
        {
            NitroSoundVoice cached = *c->v;
            int16_t live[RUN_MAX];
            uint32_t k;

            *c->v = before;
            if (!adpcm_decode_run(c, live, count) || c->v->sampleIndex != cached.sampleIndex ||
                c->v->predictor != cached.predictor || c->v->stepIndex != cached.stepIndex ||
                c->v->loopSaved != cached.loopSaved ||
                c->v->loopPredictor != cached.loopPredictor ||
                c->v->loopStepIndex != cached.loopStepIndex) {
                ++NitroSound_AdpcmVerifyMismatches;
            } else {
                for (k = 0; k < count + 2u; ++k) {
                    if (live[k] != run[k]) {
                        ++NitroSound_AdpcmVerifyMismatches;
                        break;
                    }
                }
            }
            *c->v = cached;
        }
#endif
        return 1;
    }
#ifndef HGSS_PROFILE_OFF
    ++sCacheMissBlocks;
#endif
#endif
    return adpcm_decode_run(c, run, count);
}

static size_t adpcm_render(Channel *c, int32_t *out, size_t frames) {
    const uint64_t advance = (uint64_t)(uint32_t)c->v->phase + (uint64_t)frames * c->step;
    const uint64_t count = advance >> 32;
    int16_t run[RUN_MAX];

    if (count <= RUN_MAX - 2u && adpcm_run(c, run, (uint32_t)count)) {
        if (c->interpolate) {
            adpcm_resample(c, run, (uint32_t)count, out, frames, 1);
        } else {
            adpcm_resample(c, run, (uint32_t)count, out, frames, 0);
        }
        return frames;
    }
    return adpcm_render_exact(c, out, frames);
}

/*
 * x / 127 truncated toward zero, as C's division, for |x| < 38,000,000:
 * 33818641 is ceil(2^32 / 127), whose error (111 / 2^32 per unit) stays
 * below 1/127 over that range; the sign term rounds negative quotients
 * toward zero. One SMULL and one SUB instead of GCC's general four-
 * instruction sequence (coffeepot cpu-optimization: division by a constant,
 * inspect the generated code). Callers: a 16-bit sample (at most 32768 in
 * size) times a 7-bit volume or pan, below 4,200,000. Exactness over the
 * whole range is checked by tests/native/div127_test.c.
 */
static inline int32_t div127(int32_t x) {
    return (int32_t)(((int64_t)x * 33818641) >> 32) - (x >> 31);
}

/*
 * Adds rendered samples to L and R with the channel's volume, shift and
 * pan; values (if not NULL) gets each frame's sample after volume and
 * shift. The same arithmetic as voice_mix, so the same result: a hard pan
 * adds (x * 127) / 127 = x to one side and (x * 0) / 127 = 0 to the other;
 * full volume scales by (x * 127) / 127 = x. The volume and pan divisions
 * stay separate: each truncates.
 */
static inline __attribute__((always_inline)) void
mix_scaled_loop(Channel *c, const int32_t *samples, int32_t *L, int32_t *R, int32_t *values,
                size_t frames, const int withValues) {
    const int32_t volume = c->volume;
    const int32_t panL = 127 - c->pan;
    const int32_t panR = c->pan;
    const unsigned shift = c->shift;
    size_t i;

    if (volume == 0) {
        /* Silent: (x * 0) / 127 >> shift is 0 on both sides. */
        for (i = 0; i < frames; ++i) {
            if (withValues) {
                values[i] = 0;
            }
            STATS_TAP(c, i, 0);
        }
        return;
    }
    if (panR == 0) {
        for (i = 0; i < frames; ++i) {
            const int32_t scaled = div127(samples[i] * volume) >> shift;

            if (withValues) {
                values[i] = scaled;
            }
            STATS_TAP(c, i, scaled);
            L[i] += scaled;
        }
    } else if (panL == 0) {
        for (i = 0; i < frames; ++i) {
            const int32_t scaled = div127(samples[i] * volume) >> shift;

            if (withValues) {
                values[i] = scaled;
            }
            STATS_TAP(c, i, scaled);
            R[i] += scaled;
        }
    } else if (volume == 127) {
        for (i = 0; i < frames; ++i) {
            const int32_t scaled = samples[i] >> shift;

            if (withValues) {
                values[i] = scaled;
            }
            STATS_TAP(c, i, scaled);
            L[i] += div127(scaled * panL);
            R[i] += div127(scaled * panR);
        }
    } else {
        for (i = 0; i < frames; ++i) {
            const int32_t scaled = div127(samples[i] * volume) >> shift;

            if (withValues) {
                values[i] = scaled;
            }
            STATS_TAP(c, i, scaled);
            L[i] += div127(scaled * panL);
            R[i] += div127(scaled * panR);
        }
    }
}

static void mix_scaled(Channel *c, const int32_t *samples, int32_t *L, int32_t *R, int32_t *values,
                       size_t frames) {
    if (values) {
        mix_scaled_loop(c, samples, L, R, values, frames, 1);
    } else {
        mix_scaled_loop(c, samples, L, R, NULL, frames, 0);
    }
}

/*
 * A channel's samples for a run of frames, added to L and R: what
 * voice_mix gives frame by frame, with the channel's settings and its
 * decoder in local variables; values (if not NULL) gets each frame's
 * sample. For channels that don't read what a capture writes: they don't
 * depend on the other channels within a mix.
 */
/* PCM8, PCM16, PSG and noise, and ADPCM outside the block renderer's
 * preconditions: out of line, so the ADPCM path (almost every HGSS channel)
 * stays compact in the instruction cache (coffeepot cpu-optimization:
 * keep cold paths out of hot functions). */
static __attribute__((noinline)) void mix_block_other(Channel *c, int32_t *L, int32_t *R,
                                                      int32_t *values, size_t frames) {
    NitroSoundVoice *v = c->v;
    const int32_t volume = c->volume, panL = 127 - c->pan, panR = c->pan;
    const unsigned shift = c->shift;
    const uint64_t step = c->step;
    /* step is a block constant. At the port's 32,768 Hz output rate no
     * timer value makes it exactly PHASE_ONE (SOUND_CLOCK is not a
     * multiple of 32,768), so the phase loop always has work to do; a
     * single-sample-per-frame fast path would never be entered. */
    uint64_t phase = v->phase;
    size_t i;

    if (c->format <= 1u && c->source && c->nSamples) {
        /* PCM8 / PCM16. One loop per pan case, hoisted out of the frame
         * loop; step and shift are already block constants. */
        const uint8_t *source = c->source;
        const uint32_t nSamples = c->nSamples;
        const int pcm16bit = c->format == 1u;
        const int interpolate = c->interpolate;
        const int fullVolume = volume == 127;
        uint32_t index = v->sampleIndex;
        int32_t last = v->lastSample;

        if (volume == 0) {
            /* Silent: it adds nothing to either side, but its cursor must
             * still move, or the sample it comes back on when the envelope
             * lifts would be the wrong one. Only an interpolating channel
             * reads the source here, to keep lastSample. */
            for (i = 0; i < frames; ++i) {
                if (values) {
                    values[i] = 0;
                }
                STATS_TAP(c, i, 0);
                phase += step;
                if (!pcm_advance(c, &phase, &index, &last, pcm16bit, interpolate, nSamples)) {
                    return;
                }
            }
        } else if (panL == 127) {
            /* Hard left: panR is 0, so the right side would add
             * ((x * 0) / 127) = 0. */
            for (i = 0; i < frames; ++i) {
                int32_t sample =
                    pcm16bit ? pcm16(source, index * 2u) : (int32_t)pcm8(source, index) * 256;
                int32_t scaled;

                if (interpolate) {
                    sample = lerp(last, sample, phase);
                }
                /* (sample * 127) / 127 is sample exactly, and a PCM sample
                 * times 127 cannot overflow int32. */
                if (fullVolume) {
                    scaled = sample >> shift;
                } else {
                    scaled = (sample * volume) / 127;
                    scaled >>= shift;
                }
                if (values) {
                    values[i] = scaled;
                }
                STATS_TAP(c, i, scaled);
                L[i] += scaled;
                phase += step;
                if (!pcm_advance(c, &phase, &index, &last, pcm16bit, interpolate, nSamples)) {
                    return;
                }
            }
        } else if (panL == 0) {
            /* Hard right: panL is 0, so the left side would add 0. */
            for (i = 0; i < frames; ++i) {
                int32_t sample =
                    pcm16bit ? pcm16(source, index * 2u) : (int32_t)pcm8(source, index) * 256;
                int32_t scaled;

                if (interpolate) {
                    sample = lerp(last, sample, phase);
                }
                if (fullVolume) {
                    scaled = sample >> shift;
                } else {
                    scaled = (sample * volume) / 127;
                    scaled >>= shift;
                }
                if (values) {
                    values[i] = scaled;
                }
                STATS_TAP(c, i, scaled);
                R[i] += scaled;
                phase += step;
                if (!pcm_advance(c, &phase, &index, &last, pcm16bit, interpolate, nSamples)) {
                    return;
                }
            }
        } else {
            for (i = 0; i < frames; ++i) {
                int32_t sample =
                    pcm16bit ? pcm16(source, index * 2u) : (int32_t)pcm8(source, index) * 256;
                int32_t scaled;

                if (interpolate) {
                    sample = lerp(last, sample, phase);
                }
                if (fullVolume) {
                    scaled = sample >> shift;
                } else {
                    scaled = (sample * volume) / 127;
                    scaled >>= shift;
                }
                if (values) {
                    values[i] = scaled;
                }
                STATS_TAP(c, i, scaled);
                L[i] += (scaled * panL) / 127;
                R[i] += (scaled * panR) / 127;
                phase += step;
                if (!pcm_advance(c, &phase, &index, &last, pcm16bit, interpolate, nSamples)) {
                    return;
                }
            }
        }
        v->sampleIndex = index;
        v->phase = phase;
        v->lastSample = last;
        return;
    }
    /* Anything else (PSG, noise, no data): frame by frame. */
    for (i = 0; i < frames && v->running; ++i) {
        int32_t scaled = voice_mix(c, &L[i], &R[i]);
        if (values) {
            values[i] = scaled;
        }
        STATS_TAP(c, i, scaled);
    }
}

static void mix_block(Channel *c, int32_t *L, int32_t *R, int32_t *values, size_t frames) {
    const NitroSoundVoice *v = c->v;

    if (c->format == 2u && c->source && c->nSamples && frames <= MIX_BLOCK &&
        (v->phase >> 32) == 0u && (c->step >> 32) < 2048u) {
        /* ADPCM: rendered, then mixed (see adpcm_render). */
        int32_t samples[MIX_BLOCK];
        uint64_t start = PROF_NOW();
        const size_t played = adpcm_render(c, samples, frames);

        PROF_ADD(NITRO_SOUND_STAGE_ADPCM, start);
        start = PROF_NOW();
        mix_scaled(c, samples, L, R, values, played);
        PROF_ADD(NITRO_SOUND_STAGE_SCALE, start);
        return;
    }
    mix_block_other(c, L, R, values, frames);
}

#ifndef NITRO_SOUND_EXACT_MIX
/*
 * The ordinary path (see NitroSound_Mix): channels add into interleaved
 * left/right sums with MIX_FRACTION_BITS (port_sound_gain.h).
 */

/* Held ADPCM samples from the run straight into the sums. Each output frame
 * plays the sample its phase is on. Out of line: inlined, its eleven live
 * values compete with the caller's and spill to the stack in the loop. */
static __attribute__((noinline)) void run_mix_held(Channel *c, const int16_t *run, int32_t *mix,
                                                   size_t frames, int32_t gainL, int32_t gainR) {
    const uint32_t stepWhole = (uint32_t)(c->step >> 32);
    const uint32_t stepFrac = (uint32_t)c->step;
    uint32_t frac = (uint32_t)c->v->phase;
    const int16_t *at = run + 1;
    const int32_t *const end = mix + 2u * frames;

    while (mix != end) {
        const int16_t sample = *at;
        const uint32_t next = frac + stepFrac;
        const int32_t left = mix_accumulate(mix[0], gainL, sample);
        const int32_t right = mix_accumulate(mix[1], gainR, sample);

        at += stepWhole + (next < frac ? 1u : 0u);
        frac = next;
        mix[0] = left;
        mix[1] = right;
        mix += 2;
    }
}

/* Every other channel: the exact arithmetic, added at the sums' scale. */
static __attribute__((noinline)) void mix_ordinary_other(Channel *c, int32_t *mix, size_t frames) {
    int32_t left[MIX_BLOCK], right[MIX_BLOCK];
    size_t i;

    memset(left, 0, frames * sizeof(int32_t));
    memset(right, 0, frames * sizeof(int32_t));
    mix_block(c, left, right, NULL, frames);
    for (i = 0; i < frames; ++i) {
        mix[2u * i] += left[i] * (int32_t)(1u << MIX_FRACTION_BITS);
        mix[2u * i + 1u] += right[i] * (int32_t)(1u << MIX_FRACTION_BITS);
    }
}

static __attribute__((noinline)) void mix_ordinary(Channel *c, int32_t *mix, size_t frames) {
    NitroSoundVoice *v = c->v;

    /* The same preconditions as mix_block's ADPCM branch. */
    if (c->format == 2u && !c->interpolate && c->source && c->nSamples && (v->phase >> 32) == 0u &&
        (c->step >> 32) < 2048u) {
        const uint64_t end = v->phase + (uint64_t)frames * c->step;
        const uint32_t count = (uint32_t)(end >> 32);
        int16_t run[RUN_MAX];

        if ((end >> 32) <= RUN_MAX - 2u && adpcm_run(c, run, count)) {
            const int32_t gainL = mix_gain(c->volume, 127 - c->pan, c->shift);
            const int32_t gainR = mix_gain(c->volume, c->pan, c->shift);

            if ((gainL | gainR) != 0) {
                run_mix_held(c, run, mix, frames, gainL, gainR);
            }
            v->phase = (uint32_t)end;
            v->lastSample = run[count];
            return;
        }
    }
    mix_ordinary_other(c, mix, frames);
}
#endif

#endif
