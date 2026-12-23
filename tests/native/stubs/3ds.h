/* The part of libctru the host tests of GPU command recording use. */
#ifndef TESTS_3DS_H
#define TESTS_3DS_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t u32;

#define GPUCMD_HEADER(incremental, mask, reg)                                                      \
    (((incremental) << 31) | (((mask) & 0xF) << 16) | ((reg) & 0x3FF))

extern u32 *gpuCmdBuf;
extern u32 gpuCmdBufSize;
extern u32 gpuCmdBufOffset;

#endif
