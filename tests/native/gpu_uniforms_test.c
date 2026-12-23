/* The wrapped C3D_UpdateUniforms must record the same commands as citro3d's,
 * and leave citro3d able to restore every uniform. citro3d's uniforms.c is
 * restated below, once for the reference and once behind the wrapper. */
#include <3ds.h>
#include <citro3d.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void __real_C3D_UpdateUniforms(GPU_SHADER_TYPE type);
void __wrap_C3D_UpdateUniforms(GPU_SHADER_TYPE type);

C3D_FVec C3D_FVUnif[2][C3D_FVUNIF_COUNT];
u32 C3D_IVUnif[2][C3D_IVUNIF_COUNT];
u16 C3D_BoolUnifs[2];
bool C3D_FVUnifDirty[2][C3D_FVUNIF_COUNT];
bool C3D_IVUnifDirty[2][C3D_IVUNIF_COUNT];
bool C3D_BoolUnifsDirty[2];

#define GEOMETRY_OFFSET ((u32)GPUREG_GSH_BOOLUNIFORM - (u32)GPUREG_VSH_BOOLUNIFORM)
#define LOG_WORDS 200000u
typedef struct log {
    u32 words[LOG_WORDS];
    u32 count;
} log;

static log s_logs[2];
static log *s_log;
static unsigned s_passed_on;
static u32 s_random = 0x1234567u;

/* citro3d's private state, and what the last-bound program's constants are. */
typedef struct private_state {
    bool constants_dirty[2];
    u32 constant_id[2];
    bool ever[2][C3D_FVUNIF_COUNT];
} private_state;
static private_state s_private[2];
static private_state *s_state;

static u32 next_random(u32 limit) {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random % limit;
}

void GPUCMD_Add(u32 header, const u32 *param, u32 length) {
    s_log->words[s_log->count++] = header;
    for (u32 i = 0; i < length; ++i) {
        s_log->words[s_log->count++] = param[i];
    }
}

static void citro3d_update(GPU_SHADER_TYPE type) {
    const u32 offset = type == GPU_GEOMETRY_SHADER ? GEOMETRY_OFFSET : 0u;

    if (s_state->constants_dirty[type]) {
        const u32 constant[4] = {s_state->constant_id[type], 1, 2, 3};
        GPUCMD_Add(0xC0000000u + offset, constant, 4);
        C3D_FVUnifDirty[type][constant[0]] = false;
        s_state->constants_dirty[type] = false;
    }
    for (u32 i = 0; i < C3D_FVUNIF_COUNT;) {
        if (!C3D_FVUnifDirty[type][i]) {
            ++i;
            continue;
        }
        u32 end = i;
        for (; end < C3D_FVUNIF_COUNT && C3D_FVUnifDirty[type][end]; ++end) {
            s_state->ever[type][end] = true;
        }
        GPUCMD_AddWrite(GPUREG_VSH_FLOATUNIFORM_CONFIG + offset, 0x80000000u | i);
        GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA + offset, (const u32 *)&C3D_FVUnif[type][i],
                         (end - i) * 4u);
        memset(&C3D_FVUnifDirty[type][i], 0, end - i);
        i = end;
    }
    for (u32 i = 0; i < C3D_IVUNIF_COUNT; ++i) {
        if (C3D_IVUnifDirty[type][i]) {
            GPUCMD_AddWrite(GPUREG_VSH_INTUNIFORM_I0 + offset + i, C3D_IVUnif[type][i]);
            C3D_IVUnifDirty[type][i] = false;
        }
    }
    if (C3D_BoolUnifsDirty[type]) {
        GPUCMD_AddWrite(GPUREG_VSH_BOOLUNIFORM + offset, 0x7FFF0000u | C3D_BoolUnifs[type]);
        C3D_BoolUnifsDirty[type] = false;
    }
}

void __real_C3D_UpdateUniforms(GPU_SHADER_TYPE type) {
    ++s_passed_on;
    citro3d_update(type);
}

/* What a draw may change beforehand, with the odds a picture has. */
static void change_something(GPU_SHADER_TYPE type) {
    for (u32 runs = next_random(4); runs > 0; --runs) {
        const u32 id = next_random(C3D_FVUNIF_COUNT);
        for (u32 i = id; i < C3D_FVUNIF_COUNT && i < id + 1u + next_random(9); ++i) {
            C3D_FVUnif[type][i].c[next_random(4)] = (float)next_random(1000);
            C3D_FVUnifDirty[type][i] = true;
        }
    }
    if (next_random(40) == 0) {
        C3D_IVUnifDirty[type][next_random(C3D_IVUNIF_COUNT)] = true;
    }
    if (next_random(20) == 0) { /* C3D_BindProgram */
        const u32 id = next_random(C3D_FVUNIF_COUNT);
        for (unsigned copy = 0; copy < 2; ++copy) {
            s_private[copy].constants_dirty[type] = true;
            s_private[copy].constant_id[type] = id;
        }
        C3D_BoolUnifsDirty[type] = true;
    }
}

int main(void) {
    enum { DRAWS = 200000 };

    for (unsigned draw = 0; draw < DRAWS; ++draw) {
        const GPU_SHADER_TYPE type = draw % 2u != 0 ? GPU_GEOMETRY_SHADER : GPU_VERTEX_SHADER;
        bool fv[C3D_FVUNIF_COUNT], iv[C3D_IVUNIF_COUNT];

        change_something(type);
        memcpy(fv, C3D_FVUnifDirty[type], sizeof(fv));
        memcpy(iv, C3D_IVUnifDirty[type], sizeof(iv));
        const bool bools = C3D_BoolUnifsDirty[type];
        s_logs[0].count = s_logs[1].count = 0;
        s_log = &s_logs[0];
        s_state = &s_private[0];
        citro3d_update(type);
        memcpy(C3D_FVUnifDirty[type], fv, sizeof(fv));
        memcpy(C3D_IVUnifDirty[type], iv, sizeof(iv));
        C3D_BoolUnifsDirty[type] = bools;
        s_log = &s_logs[1];
        s_state = &s_private[1];
        __wrap_C3D_UpdateUniforms(type);

        static const bool CLEAN[C3D_FVUNIF_COUNT];
        if (s_logs[0].count != s_logs[1].count ||
            memcmp(s_logs[0].words, s_logs[1].words, s_logs[0].count * sizeof(u32)) != 0 ||
            memcmp(C3D_FVUnifDirty[type], CLEAN, sizeof(CLEAN)) != 0 ||
            memcmp(&s_private[0], &s_private[1], sizeof(s_private[0])) != 0) {
            fprintf(stderr, "FAIL draw %u\n", draw);
            return EXIT_FAILURE;
        }
    }
    if (s_passed_on == 0 || s_passed_on > DRAWS / 4u) {
        fprintf(stderr, "FAIL: %u of %u draws passed on\n", s_passed_on, (unsigned)DRAWS);
        return EXIT_FAILURE;
    }
    printf("PASS GPU uniforms: %u draws, %u passed on\n", (unsigned)DRAWS, s_passed_on);
    return EXIT_SUCCESS;
}
