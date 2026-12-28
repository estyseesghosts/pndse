/* Exact-bound regression for the wrapped GPUCMD_Add.
 *
 * A command of paramlength words writes 1 header word + 1 count word +
 * (paramlength - 1) parameter words + an odd-parity pad word when
 * (paramlength - 1) is odd, i.e. paramlength + 1 + ((paramlength - 1) & 1)
 * words. For even paramlength that is paramlength + 2, one word more than
 * the guard in gpu_commands.c used to reserve, so a full command buffer
 * corrupted the word immediately after it.
 */
#include <3ds.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUFFER_WORDS 512u
#define CANARY 0xDEADBEEFu

u32 *gpuCmdBuf;
u32 gpuCmdBufSize;
u32 gpuCmdBufOffset;

void __real_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);
void __wrap_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);

static unsigned s_passed_on;

void __real_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength) {
    (void)header;
    (void)param;
    (void)paramlength;
    ++s_passed_on;
}

static u32 words_needed(u32 paramlength) {
    return paramlength + 1u + ((paramlength - 1u) & 1u);
}

int main(void) {
    static u32 buf[BUFFER_WORDS + 4];
    static u32 params[256];

    for (u32 i = 0; i < 256u; ++i) {
        params[i] = 0x10000000u + i * 7u;
    }
    gpuCmdBuf = buf;
    gpuCmdBufSize = BUFFER_WORDS;

    /* Every direct-handled length, at exact fit and one word short. */
    for (u32 paramlength = 1u; paramlength <= 256u; ++paramlength) {
        const u32 needed = words_needed(paramlength);
        const u32 header = GPUCMD_HEADER(0, 0xF, 0x123u);

        for (int short_by_one = 0; short_by_one < 2; ++short_by_one) {
            const u32 offset = BUFFER_WORDS - needed + (u32)short_by_one;
            const unsigned before = s_passed_on;

            memset(buf, 0xA5, sizeof(buf));
            buf[BUFFER_WORDS] = CANARY;
            buf[BUFFER_WORDS + 1] = CANARY ^ 1u;
            gpuCmdBufOffset = offset;
            __wrap_GPUCMD_Add(header, params, paramlength);

            if (buf[BUFFER_WORDS] != CANARY || buf[BUFFER_WORDS + 1] != (CANARY ^ 1u)) {
                fprintf(stderr, "FAIL pad-word bound: length %u, offset %u overwrote the canary\n",
                        (unsigned)paramlength, (unsigned)offset);
                return EXIT_FAILURE;
            }
            if (short_by_one) {
                if (s_passed_on != before + 1u || gpuCmdBufOffset != offset) {
                    fprintf(stderr, "FAIL fallback: length %u, offset %u\n", (unsigned)paramlength,
                            (unsigned)offset);
                    return EXIT_FAILURE;
                }
            } else {
                if (s_passed_on != before || gpuCmdBufOffset != BUFFER_WORDS) {
                    fprintf(stderr, "FAIL exact fit: length %u, offset %u, end %u\n",
                            (unsigned)paramlength, (unsigned)offset,
                            (unsigned)gpuCmdBufOffset);
                    return EXIT_FAILURE;
                }
                const u32 rest = paramlength - 1u;
                if (buf[offset] != params[0] ||
                    buf[offset + 1u] != (header | (rest << 20))) {
                    fprintf(stderr, "FAIL command header: length %u\n", (unsigned)paramlength);
                    return EXIT_FAILURE;
                }
                for (u32 i = 1u; i <= rest; ++i) {
                    if (buf[offset + 1u + i] != params[i]) {
                        fprintf(stderr, "FAIL parameter %u of length %u\n", (unsigned)i,
                                (unsigned)paramlength);
                        return EXIT_FAILURE;
                    }
                }
                if ((rest & 1u) != 0u && buf[offset + 2u + rest] != 0u) {
                    fprintf(stderr, "FAIL pad word: length %u\n", (unsigned)paramlength);
                    return EXIT_FAILURE;
                }
            }
        }
    }

    /* An out-of-range offset must never wrap into a small index. */
    {
        const unsigned before = s_passed_on;
        gpuCmdBufOffset = 0xFFFFFFFEu;
        memset(buf, 0xA5, sizeof(buf));
        buf[BUFFER_WORDS] = CANARY;
        __wrap_GPUCMD_Add(GPUCMD_HEADER(0, 0xF, 0x42u), params, 2u);
        if (s_passed_on != before + 1u || buf[BUFFER_WORDS] != CANARY ||
            gpuCmdBufOffset != 0xFFFFFFFEu) {
            fprintf(stderr, "FAIL saturated offset\n");
            return EXIT_FAILURE;
        }
    }

    printf("PASS GPU pad-word bound: lengths 1..256 at exact fit and one word short\n");
    return EXIT_SUCCESS;
}
