/*
 * gpu_commands.c: a shorter GPUCMD_Add for the commands a picture is made of.
 *
 * citro3d records a few thousand commands a picture, nearly all of one or a
 * few words. libctru's function loops over 256-word pieces, reloads its three
 * globals at every step and calls memcpy for the words. The link sends every
 * GPUCMD_Add here instead (--wrap in the port's link command); anything
 * unusual, including a full buffer, goes on to libctru.
 */
#include <3ds.h>

/* The most words one command header can describe. */
#define COMMAND_WORDS_MAX 256u

/* The names are the linker's: --wrap=GPUCMD_Add. */
void __real_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);
void __wrap_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength);

void __wrap_GPUCMD_Add(u32 header, const u32 *param, u32 paramlength) {
    const u32 offset = gpuCmdBufOffset;

    /* `- 1u` sends an empty command to libctru as well. The rest fits in
     * COMMAND_WORDS_MAX - 1 words, so the word count below cannot overflow. */
    const u32 rest = paramlength - 1u;
    /* One parameter word, one header/count word, the remaining parameters,
     * and one pad word when rest is odd. Even paramlength therefore needs
     * paramlength + 2 words, one more than without the pad. */
    const u32 words_needed = paramlength + 1u + (rest & 1u);
    if (param == NULL || rest >= COMMAND_WORDS_MAX || gpuCmdBuf == NULL ||
        offset > gpuCmdBufSize || words_needed > gpuCmdBufSize - offset) {
        __real_GPUCMD_Add(header, param, paramlength);
        return;
    }
    /* The first word, the header with the count of the others, the others,
     * and a zero when that makes an odd number of words. */
    u32 *out = gpuCmdBuf + offset;
    out[0] = param[0];
    out[1] = header | rest << 20;
    out += 2;
    for (const u32 *const end = param + paramlength; ++param != end;) {
        *out++ = *param;
    }
    if ((rest & 1u) != 0) {
        *out++ = 0;
    }
    gpuCmdBufOffset = (u32)(out - gpuCmdBuf);
}
