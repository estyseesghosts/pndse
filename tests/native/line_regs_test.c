/* The per-line register record must equal one that stores every line and then
 * looks for a difference, on frames where none, some or all lines change. */
#include "port_line_regs.h"

#include <stdio.h>
#include <stdlib.h>

#define FRAMES 4000

static _Alignas(32) unsigned char s_io[0x2000];
static NitroLineRegs s_lines;
static u8 s_expected[2][NITRO_PORT_SCREEN_H][NITRO_LINE_REGS];
static u32 s_random = 0x5eed1234u;

static u32 random_below(u32 limit) {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random % limit;
}

/* What an H-blank does: always a new V-count, sometimes a register. */
static void change_registers(u32 frame, int y) {
    s_io[6] = (unsigned char)y;
    s_io[4] = (unsigned char)random_below(256);
    const u32 kind = frame % 5u;
    const u32 offset = random_below(2) * LINE_REG_ENGINE_B + random_below(NITRO_LINE_REGS);
    if ((kind == 1 && random_below(200) == 0) || kind == 2) {
        s_io[offset] ^= 1u << random_below(8);
    } else if (kind == 3 && y == 190) {
        s_io[LINE_REG_ENGINE_B + NITRO_LINE_REGS - 1] ^= 1u; /* the last byte, the last line */
    } else if (kind == 4 && (y == 40 || y == 41)) {
        s_io[0x10] ^= 1u; /* one line, then back */
    }
}

static void fail(u32 frame, const char *what) {
    fprintf(stderr, "frame %u: %s\n", (unsigned)frame, what);
    exit(EXIT_FAILURE);
}

int main(void) {
    u32 active_frames = 0;

    for (u32 frame = 0; frame < FRAMES; ++frame) {
        for (int y = 0; y < NITRO_PORT_SCREEN_H; ++y) {
            line_regs_keep(&s_lines, y, s_io);
            for (int engine = 0; engine < 2; ++engine) {
                memcpy(s_expected[engine][y], s_io + engine * LINE_REG_ENGINE_B, NITRO_LINE_REGS);
                memset(s_expected[engine][y] + 4, 0, 4);
            }
            change_registers(frame, y);
        }
        int differ = 0;
        for (int y = 1; y < NITRO_PORT_SCREEN_H; ++y) {
            differ |= memcmp(s_expected[0][y], s_expected[0][0], NITRO_LINE_REGS) != 0;
            differ |= memcmp(s_expected[1][y], s_expected[1][0], NITRO_LINE_REGS) != 0;
        }
        if ((s_lines.active != 0) != (differ != 0)) {
            fail(frame, "wrong answer to whether the lines differ");
        }
        if (differ && memcmp(s_lines.regs, s_expected, sizeof(s_expected)) != 0) {
            fail(frame, "a stored line is wrong");
        }
        active_frames += differ != 0;
    }
    if (active_frames < FRAMES / 2 || active_frames > FRAMES * 9 / 10) {
        fail(active_frames, "the frames do not cover both cases");
    }
    printf("PASS line registers: %u frames, %u with lines that differ\n", (unsigned)FRAMES,
           (unsigned)active_frames);
    return EXIT_SUCCESS;
}
