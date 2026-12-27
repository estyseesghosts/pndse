#!/usr/bin/env python3
"""Host lifecycle tests for the real kj_g3.c init/shutdown contract.

The production source is included with the same minimal DS stubs used by the
differential harness. No game state is fabricated: the test calls only the
real kj_g3_init()/kj_g3_shutdown() and inspects the state they own.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from string import Template

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src/runtime/kj_g3.c"

HARNESS = Template(r"""
#include $SOURCE

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

uint64_t svcGetSystemTick(void) { return 0; }
void NitroPort_Log(const char *fmt, ...) { (void)fmt; }
unsigned char NitroPort_IoReg[0x4000];
unsigned char NitroPort_Pltt[0x400];

static uint32_t s_words[16];
/* Volatile so the compiler does not fold away the caller's NULL argument. */
static volatile unsigned s_push_op = 0x11;

int main(void) {
    kj_g3_vertex *verts[2];
    uint16_t *indices[2];
    for (int i = 0; i < 2; ++i) {
        verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(*verts[i]));
        indices[i] = calloc(KJ_G3_MAX_INDICES, sizeof(*indices[i]));
        assert(verts[i] != NULL && indices[i] != NULL);
    }
    kj_g3_storage st = {{verts[0], verts[1]}, {indices[0], indices[1]}};

    /* Init borrows the renderer's buffers and establishes the fresh-DS
     * defaults that C static storage alone would leave implicit. */
    kj_g3_init(&st);
    for (int i = 0; i < 2; ++i) {
        assert(s_buf[i].verts == verts[i]);
        assert(s_buf[i].indices == indices[i]);
        assert(s_buf[i].frame.vert_count == 0u);
    }
    assert(s_proj.m[0][0] == KJ_G3_FX_ONE && s_pos.m[1][1] == KJ_G3_FX_ONE);
    assert(s_vec.m[2][2] == KJ_G3_FX_ONE && s_tex.m[3][3] == KJ_G3_FX_ONE);
    assert(s_capture_requested && s_capture_scene && !s_have_display);
    NitroPort_PlayerBillboard(&st);
    assert(NitroPort_PlayerDrawBegin(verts) == UINT32_MAX);
    unsigned first = NitroPort_PlayerDrawBegin(&st);
    assert(first == 0 && kj_g3_player_rgb() == 0xffffffu);
    NitroPort_PlayerDrawEnd(first);
    assert(kj_g3_player_rgb() == 0xffffffu);
    verts[s_build][0] = (kj_g3_vertex){.r = 22, .g = 33, .b = 44};
    s_buf[s_build].frame.vert_count = 1;
    NitroPort_PlayerDrawEnd(first);
    assert(kj_g3_player_rgb() == 0x2c2116u);
    s_buf[s_build].frame.vert_count = 0;
    NitroPort_PlayerBillboardDeleted(&st);
    assert(NitroPort_PlayerDrawBegin(&st) == UINT32_MAX);

    assert(s_slot_gid == UINT32_MAX);
    assert(s_light_half[0][2] == -KJ_G3_FX_ONE / 2);
    assert(kj_g3_dl_store_used() == 0u); /* init does not own the buffers */
    puts("PASS g3 lifecycle: init borrows renderer buffers and sets fresh state");

    /* MTX_PUSH has no parameters and NNS_G3dGePushMtx passes NULL: the
     * dispatcher must not read the argument pointer. */
    NitroPort_GxCommands(s_push_op, NULL, 0);
    assert(s_proj_sp == 1);
    puts("PASS g3 lifecycle: MTX_PUSH accepts a NULL parameter pointer");

    /* Shutdown releases only G3-owned storage and invalidates the borrow.
     * The caller still owns and frees the buffers afterward. */
    kj_g3_shutdown();
    for (int i = 0; i < 2; ++i) {
        assert(s_buf[i].verts == NULL && s_buf[i].indices == NULL);
    }
    dl_entry *e = kj_g3_dl_store_lookup(s_words, 16u);
    assert(e != NULL && e->ptr == NULL);
    assert(kj_g3_dl_store_used() == 0u);
    kj_g3_shutdown(); /* repeated teardown is safe */
    puts("PASS g3 lifecycle: shutdown invalidates borrow and clears cache/arena");

    /* A caller cannot rely on state surviving shutdown: no borrowed pointer
     * remains and no cache entry is live. Re-initialisation is explicitly
     * unsupported and is refused rather than resurrecting stale live state. */
    kj_g3_init(&st);
    assert(s_buf[0].verts == NULL && s_buf[1].indices == NULL);
    for (int i = 0; i < 2; ++i) {
        free(verts[i]);
        free(indices[i]);
    }
    puts("PASS g3 lifecycle: renderer keeps buffer ownership; no stale state");
    return 0;
}
""").substitute({"SOURCE": f'"{SOURCE.as_posix()}"'})


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-g3life-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(
            "#include <stdint.h>\n#define SYSCLOCK_ARM11 268111856u\n"
            "uint64_t svcGetSystemTick(void);\n", encoding="utf-8")
        (tmp / "citro3d.h").write_text(
            "#include <stdint.h>\nuint32_t C3D_FrameCounter(int);\n", encoding="utf-8")
        (tmp / "nitro.h").write_text(
            "#include <stdint.h>\ntypedef uint64_t u64; typedef uint32_t u32;\n", encoding="utf-8")
        (tmp / "nitro_port.h").write_text(
            "#include <stddef.h>\n#include <stdint.h>\nvoid NitroPort_Log(const char *, ...);\n",
            encoding="utf-8")
        shutil.copy(ROOT / "src/compat/nitro/include/nitro_port_gx3d.h", tmp)
        harness = tmp / "g3_lifecycle.c"
        harness.write_text(HARNESS, encoding="utf-8")
        exe = tmp / "g3_lifecycle.exe"
        # -O0 keeps the MTX_PUSH NULL-argument regression from being folded away.
        common = [cc, "-std=gnu11", "-O0", "-Wall", "-Wextra", "-fwrapv",
                  "-Wno-unused-function", "-Wno-unused-variable",
                  "-fno-strict-aliasing", "-DKJ_G3_CPU_LIGHTING", "-DKJ_G3_NO_CULL",
                  "-DHGSS_PROFILE_OFF", "-I", str(tmp), "-I", str(ROOT / "src"),
                  "-I", str(ROOT / "src/runtime"),
                  "-I", str(ROOT / "src/compat/nitro/include"),
                  str(ROOT / "tests/native/field_view_stubs.c"),
                  str(ROOT / "src/runtime/kj_g3_matrix.c"),
                  str(ROOT / "src/runtime/kj_g3_arena.c"),
                  str(ROOT / "src/runtime/kj_g3_dl_store.c"),
                  str(ROOT / "src/runtime/kj_g3_dl_trust.c"),
                  str(ROOT / "src/runtime/kj_g3_vertex_reuse.c")]
        subprocess.run([*common, harness.as_posix(), "-o", exe.as_posix()], check=True)
        subprocess.run([exe.as_posix()], check=True)


if __name__ == "__main__":
    main()
