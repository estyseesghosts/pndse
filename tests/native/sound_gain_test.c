/*
 * The mixer's fused gain path against its exact arithmetic
 * (NITRO_SOUND_EXACT_MIX). The same random register programs go through
 * both; the built variant prints its output and state, and
 * tests/native/test_sound_gain.py compares the two.
 *
 * Usage: sound_gain_test OUT.pcm   (voice and register state on stdout)
 *
 * Sample addresses are 32-bit in the sound registers: link with -no-pie.
 */
#include <stdio.h>
#include <stdlib.h>

#include SOURCE

#define MEMORY_BYTES 0x8000u
#define PROGRAMS 400u
#define STRETCHES 40u
#define STRETCH_FRAMES 171u

static uint8_t s_memory[MEMORY_BYTES] __attribute__((aligned(4)));
static NitroSoundChip s_chip;
static uint32_t s_rng = 42u;

static uint32_t below(uint32_t limit) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng % limit;
}

static void put16(unsigned offset, uint32_t value) {
    put8(offset, (uint8_t)value);
    put8(offset + 1u, (uint8_t)(value >> 8));
}

static uint32_t random_ctrl(void) {
    static const uint8_t pans[] = {0u, 64u, 127u};
    const uint32_t pan = below(2u) ? pans[below(3u)] : below(128u);
    const uint32_t volume = below(4u) ? below(128u) : 127u;

    return volume | (below(4u) << 8) | (pan << 16);
}

static void start_note(unsigned channel) {
    const unsigned base = CHANNEL_BASE(channel);
    const uint32_t format = below(8u) ? 2u : below(4u);
    const uint32_t words = 2u + below(400u);
    const uint32_t offset = below((MEMORY_BYTES / 4u) - 500u) * 4u;
    const uint32_t ctrl =
        random_ctrl() | (below(8u) << 24) | ((1u + below(2u)) << 27) | (format << 29);

    s_memory[offset + 2u] = (uint8_t)below(89u);
    s_memory[offset + 3u] = 0u;
    put32(base + REG_CNT, 0u);
    NitroSound_KeyOn(&s_chip, channel);
    put32(base + REG_SAD, (uint32_t)(uintptr_t)&s_memory[offset]);
    put16(base + REG_TIMER, 0x10000u - 250u - below(1800u));
    put16(base + REG_LOOP, below(words));
    put32(base + REG_LENGTH, words);
    put32(base + REG_CNT, ctrl | 0x80000000u);
}

int main(int argc, char **argv) {
    int16_t output[2u * STRETCH_FRAMES];
    FILE *pcm = argc == 2 ? fopen(argv[1], "wb") : NULL;

    if (pcm == NULL) {
        return 2;
    }
    for (unsigned program = 0; program < PROGRAMS; ++program) {
        NitroSound_Reset(&s_chip, NITRO_SOUND_RATE);
        s_chip.outputShift = 1u;
        put8(0x500u, program % 4u ? 127u : (uint8_t)below(128u));
        for (unsigned i = 0; i < MEMORY_BYTES; ++i) {
            s_memory[i] = (uint8_t)below(256u);
        }
        for (unsigned stretch = 0; stretch < STRETCHES; ++stretch) {
            const unsigned channel = below(NITRO_SOUND_CHANNEL_COUNT);
            const uint32_t on = reg32(CHANNEL_BASE(channel)) & 0xff000000u;

            if (below(3u)) {
                start_note(channel);
            } else {
                put32(CHANNEL_BASE(channel), on | random_ctrl());
            }
            const size_t frames = 1u + below(STRETCH_FRAMES);

            NitroSound_Mix(&s_chip, output, frames);
            if (fwrite(output, 4u, frames, pcm) != frames) {
                return 2;
            }
            for (unsigned c = 0; c < NITRO_SOUND_CHANNEL_COUNT; ++c) {
                const NitroSoundVoice *v = &s_chip.voice[c];

                printf("%08x %u", reg32(CHANNEL_BASE(c)), v->running);
                if (v->running) {
                    printf(" %u %llx %d %d %x", v->sampleIndex, (unsigned long long)v->phase,
                           v->predictor, v->stepIndex, v->noise);
                }
                putchar('\n');
            }
        }
    }
    return fclose(pcm) == 0 ? 0 : 2;
}
