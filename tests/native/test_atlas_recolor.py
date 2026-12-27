#!/usr/bin/env python3
"""Host test: recolouring atlas slots in place equals looking every tile up.

The real atlas.c is compiled twice into one program. One copy keeps its slots
and is recoloured with kj_atlas_recolor(); the other looks every tile up again
with kj_atlas_tile(). After each random palette change (none, one colour, many,
or several versions while the slots are unused) every slot must hold the same
texels. The PICA is not exercised.
"""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CTRU = r"""
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef struct { void *data; } C3D_Tex;
enum { GPU_RGBA5551, GPU_NEAREST, GPU_CLAMP_TO_EDGE };
static inline bool C3D_TexInit(C3D_Tex *t, int w, int h, int f) {
    (void)f;
    t->data = calloc((size_t)w * (size_t)h, 2);
    return t->data != NULL;
}
static inline void C3D_TexDelete(C3D_Tex *t) { free(t->data); }
#define C3D_TexSetFilter(t, a, b) ((void)(t))
#define C3D_TexSetWrap(t, a, b) ((void)(t))
"""

# The second copy's exported names, so both link into one program.
NAMES = ("init", "exit", "begin_frame", "texture", "take_stats", "tile", "touch", "recolor")

HARNESS = r"""
#include "graphics/resources/atlas.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

void kj_log(const char *fmt, ...) { (void)fmt; }
bool full_init(void);
void full_exit(void);
void full_begin_frame(void);
C3D_Tex *full_texture(void);
void full_palette_check(kj_palette *p);
kj_tile_ref full_tile(uint32_t source, const uint8_t *tile, uint32_t offset, bool bpp8,
                      kj_palette *pal, uint32_t pal_id);

enum { TILES = 300, PALETTES = 5 };

static uint32_t s_seed = 12345;
static uint32_t rnd(uint32_t n) {
    s_seed = s_seed * 1664525u + 1013904223u;
    return (s_seed >> 8) % n;
}

static uint16_t s_colors[PALETTES][256];
static kj_palette s_kept[PALETTES], s_full[PALETTES];
static uint8_t s_tiles[TILES][64];

static void tile_equality(void) {
    static uint16_t colors[256];
    kj_palette pal = {0};
    for (unsigned i = 0; i < 256; ++i) {
        colors[i] = (uint16_t)i;
    }
    pal.colors = colors;
    pal.count = 256;
    kj_palette_check(&pal);

    _Alignas(4) uint8_t storage[2][68];
    for (unsigned bpp8 = 0; bpp8 < 2; ++bpp8) {
        const size_t nbytes = bpp8 ? 64u : 32u;
        for (unsigned shift = 0; shift < 2; ++shift) {
            memset(storage[shift], 0, sizeof(storage[shift]));
            uint8_t *tile = storage[shift] + shift;
            for (size_t i = 0; i < nbytes; ++i) {
                tile[i] = bpp8 ? (uint8_t)(i + 1u) : (uint8_t)(0x11u * (1u + (i % 15u)));
            }
            const uint32_t offset = 0x8000u + bpp8 * 0x100u + shift * 0x40u;
            const kj_tile_ref first = kj_atlas_tile(9u, tile, offset, bpp8 != 0, &pal, 7u);
            assert(first.valid && !first.transparent);
            const uint16_t *tex = kj_atlas_texture()->data;
            uint16_t expected[64];
            memcpy(expected, tex + (size_t)first.slot * 64u, sizeof(expected));
            const kj_tile_ref same = kj_atlas_tile(9u, tile, offset, bpp8 != 0, &pal, 7u);
            assert(same.slot == first.slot && same.valid && !same.transparent);
            assert(memcmp(tex + (size_t)first.slot * 64u, expected, sizeof(expected)) == 0);
            for (unsigned end = 0; end < 2; ++end) {
                const size_t at = end == 0 ? 0u : nbytes - 1u;
                const uint8_t old = tile[at];
                tile[at] = (uint8_t)(old ^ 0x01u);
                const kj_tile_ref changed =
                    kj_atlas_tile(9u, tile, offset, bpp8 != 0, &pal, 7u);
                assert(changed.slot == first.slot && changed.valid);
                assert(memcmp(tex + (size_t)changed.slot * 64u, expected, sizeof(expected)) != 0);
                tile[at] = old;
                const kj_tile_ref restored =
                    kj_atlas_tile(9u, tile, offset, bpp8 != 0, &pal, 7u);
                assert(restored.slot == first.slot && restored.valid);
                assert(memcmp(tex + (size_t)restored.slot * 64u, expected,
                              sizeof(expected)) == 0);
            }
        }
    }
}

int main(void) {
    uint16_t kept[TILES], full[TILES];
    uint32_t compared = 0, changed = 0;

    assert(kj_atlas_init() && full_init());
    for (uint32_t p = 0; p < PALETTES; ++p) {
        for (uint32_t i = 0; i < 256; ++i) {
            s_colors[p][i] = (uint16_t)rnd(0x8000);
        }
        s_kept[p].colors = s_full[p].colors = s_colors[p];
        s_kept[p].count = s_full[p].count = p < 3 ? 16 : 256;
    }
    for (uint32_t t = 0; t < TILES; ++t) {
        for (uint32_t i = 0; i < 64; ++i) {
            s_tiles[t][i] = (uint8_t)(rnd(3) == 0 ? 0 : rnd(256));
        }
        s_tiles[t][0] = 0x11;
    }
    for (uint32_t frame = 0; frame < 2000; ++frame) {
        kj_atlas_begin_frame();
        full_begin_frame();
        const uint32_t edits = frame % 4 == 0 ? 0 : frame % 4 == 3 ? 200 : 1;
        for (uint32_t e = 0; e < edits; ++e) {
            s_colors[rnd(PALETTES)][rnd(256)] = (uint16_t)rnd(0x8000);
        }
        /* Some frames only the palettes are looked at, so slots fall more
         * than one version behind. */
        const bool idle = frame != 0 && rnd(5) == 0;
        for (uint32_t p = 0; idle && p < PALETTES; ++p) {
            kj_palette_check(&s_kept[p]);
        }
        if (idle) {
            continue;
        }
        for (uint32_t t = 0; t < TILES; ++t) {
            const uint32_t p = t % PALETTES;
            full_palette_check(&s_full[p]);
            full[t] = full_tile(1, s_tiles[t], t * 64, p >= 3, &s_full[p], p).slot;
            if (frame == 0) {
                kj_palette_check(&s_kept[p]);
                kept[t] = kj_atlas_tile(1, s_tiles[t], t * 64, p >= 3, &s_kept[p], p).slot;
            }
        }
        if (frame != 0) {
            const uint32_t before = s_kept[0].version;
            kj_atlas_recolor(kept, TILES, s_kept);
            changed += before != s_kept[0].version;
        }
        const uint16_t *a = kj_atlas_texture()->data, *b = full_texture()->data;
        for (uint32_t t = 0; t < TILES; ++t, ++compared) {
            assert(memcmp(a + kept[t] * 64u, b + full[t] * 64u, 128) == 0);
        }
    }
    assert(changed > 100);
    tile_equality();
    kj_atlas_exit();
    full_exit();
    printf("PASS atlas recolour equals a full lookup: %u tiles compared\n", (unsigned)compared);
    return 0;
}
"""


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="kj-recolor-") as tmp:
        tmp = Path(tmp)
        (tmp / "3ds.h").write_text(CTRU, encoding="utf-8")
        (tmp / "citro3d.h").write_text('#include "3ds.h"\n', encoding="utf-8")
        harness = tmp / "recolor.c"
        harness.write_text(HARNESS, encoding="utf-8")
        atlas = (ROOT / "src/graphics/resources/atlas.c").as_posix()
        flags = [cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-DHGSS_PROFILE_OFF",
                 "-I", tmp.as_posix(), "-I", (ROOT / "src").as_posix()]
        renames = [f"-Dkj_atlas_{name}=full_{name}" for name in NAMES]
        renames.append("-Dkj_palette_check=full_palette_check")
        subprocess.run([*flags, *renames, "-c", atlas, "-o", (tmp / "full.o").as_posix()],
                       check=True)
        exe = (tmp / "recolor.exe").as_posix()
        subprocess.run([*flags, harness.as_posix(), atlas, (tmp / "full.o").as_posix(),
                        "-o", exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
