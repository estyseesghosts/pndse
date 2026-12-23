/* The part of citro3d the host tests use. */
#ifndef TESTS_CITRO3D_H
#define TESTS_CITRO3D_H

#include "3ds.h"
#include <stdbool.h>

typedef uint16_t u16;
typedef struct {
    int unused;
} C3D_Tex;
typedef struct {
    int unused;
} C3D_RenderTarget;
typedef enum { GPU_VERTEX_SHADER = 0, GPU_GEOMETRY_SHADER = 1 } GPU_SHADER_TYPE;
typedef struct {
    float c[4];
} C3D_FVec;

#define C3D_FVUNIF_COUNT 96
#define C3D_IVUNIF_COUNT 4

#define GPUREG_GSH_BOOLUNIFORM 0x0280
#define GPUREG_VSH_BOOLUNIFORM 0x02B0
#define GPUREG_VSH_INTUNIFORM_I0 0x02B1
#define GPUREG_VSH_FLOATUNIFORM_CONFIG 0x02C0
#define GPUREG_VSH_FLOATUNIFORM_DATA 0x02C1

void GPUCMD_Add(u32 header, const u32 *param, u32 length);
#define GPUCMD_AddWrites(reg, vals, num) GPUCMD_Add(GPUCMD_HEADER(0, 0xF, reg), vals, num)
static inline void GPUCMD_AddWrite(u32 reg, u32 value) {
    GPUCMD_Add(GPUCMD_HEADER(0, 0xF, reg), &value, 1);
}

extern C3D_FVec C3D_FVUnif[2][C3D_FVUNIF_COUNT];
extern u32 C3D_IVUnif[2][C3D_IVUNIF_COUNT];
extern u16 C3D_BoolUnifs[2];
extern bool C3D_FVUnifDirty[2][C3D_FVUNIF_COUNT];
extern bool C3D_IVUnifDirty[2][C3D_IVUNIF_COUNT];
extern bool C3D_BoolUnifsDirty[2];

#endif
