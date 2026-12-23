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

    /* `- 1u` sends an empty command to libctru as well. */
    if (param == NULL || paramlength - 1u >= COMMAND_WORDS_MAX || gpuCmdBuf == NULL ||
        offset + paramlength + 1u > gpuCmdBufSize) {
        __real_GPUCMD_Add(header, param, paramlength);
        return;
    }
    /* The first word, the header with the count of the others, the others,
     * and a zero when that makes an odd number of words. */
    u32 *out = gpuCmdBuf + offset;
    const u32 rest = paramlength - 1u;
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
