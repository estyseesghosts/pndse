/*
 * gpu_uniforms.c: a shorter C3D_UpdateUniforms.
 *
 * citro3d calls it twice for every draw, once for each kind of shader, and it
 * walks 96 flags one at a time to find the few that are set. The link sends
 * the calls here instead (--wrap in the port's link command), where the flags
 * are read four at a time. Whatever needs citro3d's private state goes on to
 * citro3d:
 *
 * - the constants of a newly bound program, which always come with a changed
 *   set of bool uniforms (uniforms.c, C3Di_LoadShaderUniforms);
 * - the first upload of each uniform, which citro3d notes so that it can
 *   restore the uniforms after another program has used the GPU.
 */
#include <3ds.h>
#include <citro3d.h>
#include <string.h>

/* From a vertex shader register to the geometry shader one (it is below). */
#define GEOMETRY_OFFSET ((u32)GPUREG_GSH_BOOLUNIFORM - (u32)GPUREG_VSH_BOOLUNIFORM)
#define FLAG_WORDS (C3D_FVUNIF_COUNT / 4u)

/* The names are the linker's: --wrap=C3D_UpdateUniforms. */
void __real_C3D_UpdateUniforms(GPU_SHADER_TYPE type);
void __wrap_C3D_UpdateUniforms(GPU_SHADER_TYPE type);

/* Uniforms citro3d has uploaded itself at least once. */
static bool s_noted[2][C3D_FVUNIF_COUNT];

static u32 load_flags(const bool *flags) {
    u32 word;
    memcpy(&word, flags, sizeof(word));
    return word;
}

/* Leave it all to citro3d. */
static void pass_on(GPU_SHADER_TYPE type) {
    const bool *dirty = C3D_FVUnifDirty[type];

    /* With a new program, one of its constants may replace a changed uniform,
     * which citro3d then does not note. */
    for (unsigned i = 0; !C3D_BoolUnifsDirty[type] && i < C3D_FVUNIF_COUNT; ++i) {
        s_noted[type][i] = s_noted[type][i] || dirty[i];
    }
    __real_C3D_UpdateUniforms(type);
}

void __wrap_C3D_UpdateUniforms(GPU_SHADER_TYPE type) {
    _Static_assert(sizeof(bool) == 1 && C3D_IVUNIF_COUNT == 4 && C3D_FVUNIF_COUNT % 4 == 0,
                   "flags are read four at a time");
    const u32 offset = type == GPU_GEOMETRY_SHADER ? GEOMETRY_OFFSET : 0u;
    bool *dirty = C3D_FVUnifDirty[type];

    if (C3D_BoolUnifsDirty[type] || load_flags(C3D_IVUnifDirty[type]) != 0u) {
        pass_on(type);
        return;
    }
    for (unsigned word = 0; word < FLAG_WORDS; ++word) {
        while (load_flags(dirty + word * 4u) != 0u) {
            unsigned first = word * 4u;
            while (!dirty[first]) {
                ++first;
            }
            /* The run may reach into the next words, which then read clean. */
            unsigned end = first;
            for (; end < C3D_FVUNIF_COUNT && dirty[end]; ++end) {
                if (!s_noted[type][end]) {
                    pass_on(type); /* uploads this run and the rest */
                    return;
                }
            }
            GPUCMD_AddWrite(GPUREG_VSH_FLOATUNIFORM_CONFIG + offset, 0x80000000u | first);
            GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA + offset,
                             (const u32 *)&C3D_FVUnif[type][first], (end - first) * 4u);
            memset(dirty + first, 0, end - first);
        }
    }
}
