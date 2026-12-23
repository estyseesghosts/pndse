/* The wrapped GPUCMD_Add must leave the same buffer as libctru's, whose
 * behaviour the reference below restates, and pass on what it does not do. */
#include <3ds.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUFFER_WORDS 4096u
#define PIECE_WORDS 256u

u32 *gpuCmdBuf;
u32 gpuCmdBufSize;
u32 gpuCmdBufOffset;

void __real_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);
void __wrap_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);

static unsigned s_passed_on, s_overflows;
static u32 s_random = 0x1234567u;

static u32 next_random(void) {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random;
}

/* libctru 2.x, gpu.c. */
static void reference(u32 header, const u32 *param, u32 paramlength) {
    if (paramlength == 0) {
        paramlength = 1;
    }
    while (paramlength != 0) {
        const u32 n = paramlength < PIECE_WORDS ? paramlength : PIECE_WORDS;
        if (gpuCmdBuf == NULL || gpuCmdBufOffset + n + 1u > gpuCmdBufSize) {
            ++s_overflows; /* svcBreak on the console */
            return;
        }
        gpuCmdBuf[gpuCmdBufOffset++] = param != NULL ? param[0] : 0;
        gpuCmdBuf[gpuCmdBufOffset++] = header | (n - 1u) << 20;
        for (u32 i = 1; i < n; ++i) {
            gpuCmdBuf[gpuCmdBufOffset++] = param != NULL ? param[i] : 0;
        }
        if (((n - 1u) & 1u) != 0) {
            gpuCmdBuf[gpuCmdBufOffset++] = 0;
        }
        if ((header & 0x80000000u) != 0) {
            header += n;
        }
        param += param != NULL ? n : 0;
        paramlength -= n;
    }
}

void __real_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength) {
    ++s_passed_on;
    reference(header, param, paramlength);
}

int main(void) {
    static u32 expected[BUFFER_WORDS + 8], got[BUFFER_WORDS + 8], words[700];
    unsigned direct = 0;

    for (unsigned i = 0; i < 700; ++i) {
        words[i] = next_random();
    }
    for (unsigned round = 0; round < 2000; ++round) {
        u32 expected_offset = 0, got_offset = 0;
        memset(expected, 0xA5, sizeof(expected));
        memset(got, 0xA5, sizeof(got));
        gpuCmdBufSize = round % 10u == 0 ? 60u + next_random() % 60u : BUFFER_WORDS;
        for (unsigned call = 0; call < 100; ++call) {
            static const u32 lengths[] = {1, 1, 1, 2, 3, 4, 9, 0, 255, 256, 257, 600};
            const u32 length = lengths[next_random() % (call % 9u != 0 ? 8u : 12u)];
            const u32 header = GPUCMD_HEADER(next_random() & 1u, 0xF, next_random());
            const u32 *const param = next_random() % 50u == 0 ? NULL : words + next_random() % 90u;

            const unsigned overflows = s_overflows, passed_on = s_passed_on;
            gpuCmdBuf = expected;
            gpuCmdBufOffset = expected_offset;
            reference(header, param, length);
            expected_offset = gpuCmdBufOffset;
            const unsigned expected_overflow = s_overflows - overflows;
            gpuCmdBuf = got;
            gpuCmdBufOffset = got_offset;
            __wrap_GPUCMD_Add(header, param, length);
            got_offset = gpuCmdBufOffset;
            direct += s_passed_on == passed_on;
            if (s_overflows - overflows != 2u * expected_overflow ||
                expected_offset != got_offset || memcmp(expected, got, sizeof(got)) != 0) {
                fprintf(stderr, "FAIL round %u call %u: %u words\n", round, call,
                        (unsigned)length);
                return EXIT_FAILURE;
            }
            if (expected_overflow != 0) {
                break;
            }
        }
    }
    if (s_overflows == 0 || direct == 0 || s_passed_on == 0) {
        fprintf(stderr, "FAIL: a path was never taken\n");
        return EXIT_FAILURE;
    }
    printf("PASS GPU commands: %u written directly, %u passed on\n", direct, s_passed_on);
    return EXIT_SUCCESS;
}
