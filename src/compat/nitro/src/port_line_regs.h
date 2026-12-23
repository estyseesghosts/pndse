/*
 * port_line_regs.h: record a frame's display registers line by line.
 *
 * In nearly every frame the game's H-blank handlers change nothing, and then
 * nobody reads the record. Storing all 192 lines writes 43 KB, almost three
 * times the 16 KiB data cache, so the lines are stored only from the first
 * one that differs; until then each is compared with line 0.
 */
#ifndef PORT_LINE_REGS_H
#define PORT_LINE_REGS_H

#include <nitro_port.h>
#include <string.h>

#define LINE_REG_WORDS (NITRO_LINE_REGS / 4)
#define LINE_REG_ENGINE_B 0x1000

/* DISPSTAT and VCOUNT draw nothing, and the V-count is each line's own, so
 * they are stored as zero and not compared. */
#define LINE_REG_STATUS_WORD 1

static inline void line_regs_store(NitroLineRegs *lines, int y, const unsigned char *io)
{
    for (int engine = 0; engine < 2; engine++) {
        memcpy(lines->regs[engine][y], io + engine * LINE_REG_ENGINE_B, NITRO_LINE_REGS);
        memset(lines->regs[engine][y] + LINE_REG_STATUS_WORD * 4, 0, 4);
    }
}

/* Does an engine's register block differ from its stored line 0? The first
 * four words hold the one that is skipped; the rest go four at a time. */
static inline int line_regs_differ(const u32 *now, const u32 *first)
{
    if (now[0] != first[0] || now[2] != first[2] || now[3] != first[3]) {
        return 1;
    }
    for (int i = 4; i < LINE_REG_WORDS; i += 4) {
        if (((now[i] ^ first[i]) | (now[i + 1] ^ first[i + 1]) | (now[i + 2] ^ first[i + 2]) |
             (now[i + 3] ^ first[i + 3])) != 0) {
            return 1;
        }
    }
    return 0;
}

/* Take the registers as they are on line `y`; lines come in order from 0.
 * `io` is the register block, 4-byte aligned. After the last line, `active`
 * says whether any two lines differ, and only then are the lines stored. */
static inline void line_regs_keep(NitroLineRegs *lines, int y, const unsigned char *io)
{
    if (y == 0) {
        lines->active = 0;
        line_regs_store(lines, 0, io);
        return;
    }
    if (!lines->active) {
        if (!line_regs_differ((const u32 *)io, (const u32 *)lines->regs[0][0]) &&
            !line_regs_differ((const u32 *)(io + LINE_REG_ENGINE_B),
                              (const u32 *)lines->regs[1][0])) {
            return;
        }
        lines->active = 1;
        for (int engine = 0; engine < 2; engine++) {
            for (int same = 1; same < y; same++) {
                memcpy(lines->regs[engine][same], lines->regs[engine][0], NITRO_LINE_REGS);
            }
        }
    }
    line_regs_store(lines, y, io);
}

#endif
