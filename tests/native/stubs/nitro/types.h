/* The NitroSDK type names nitro_port.h uses, for host tests without the SDK. */
#ifndef TESTS_NITRO_TYPES_H
#define TESTS_NITRO_TYPES_H

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
/* The DS compiler aligns 64-bit integers to 4 bytes. */
typedef uint64_t u64 __attribute__((aligned(4)));
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64 __attribute__((aligned(4)));
typedef int BOOL;

#endif
