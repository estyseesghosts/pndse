/* Stand-in for the NitroSDK umbrella header: the types the engine uses. */
#ifndef STUB_NITRO_H
#define STUB_NITRO_H

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
/* The DS ABI aligns 64-bit values to 4 bytes. */
typedef uint64_t u64 __attribute__((aligned(4)));
typedef int32_t s32;
typedef int BOOL;

#endif
