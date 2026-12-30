#!/usr/bin/env python3
"""A3#12 regression for P8's inert per-range watch stamps (g2d_retained.c).

Compiles the real retained-layer exact helpers and the real P8 watch block
against a byte-counting kj_bytes_same spy, then checks:

* the adoption wrappers are inert by default (full byte scans, even if a
  region is watched and written);
* once opted in, a clean watched range skips the map + character scans, and
  kj_g2d_watch_skipped_bytes accounts for exactly those bytes;
* a write through the watched path forces the exact scan and rebuild;
* an unwatched range (the FLD3D_CI_DarkenCapturedScreen hazard) always scans;
* the OBJ adoption wrapper has the same behaviour.
"""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"
WATCH_BEGIN = "/* P8: watch stamps */"
WATCH_END = "/* ------------------------------------------------------- affine retention */"


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end]


CODE = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HGSS_PROFILE_OFF
#define KJ_G2D_MAP_MAX 8192u
#define KJ_G2D_CACHE_QUADS 8192u
#define KJ_G2D_CACHE_KEY_BYTES 64u
#define KJ_G2D_EDGE_QUADS 48u
#define KJ_G2D_WATCH_UNWATCHED UINT32_MAX

typedef struct { int16_t x, y; } kj_v2d;
typedef struct {
    bool valid;
    uint8_t key[KJ_G2D_CACHE_KEY_BYTES];
    uint16_t pal[256];
    uint8_t map[KJ_G2D_MAP_MAX];
    uint32_t map_off, map_len;
    uint8_t *chars;
    uint32_t char_lo, char_len, char_cap;
    uint8_t ext[0x2000];
    const uint8_t *ext_src;
    uint8_t oam[0x400];
    int8_t oam_wide_dx[128];
    uint16_t slots[KJ_G2D_CACHE_QUADS];
    uint32_t count;
    kj_v2d *quads, *band, *edge;
} kj_g2d_layer_cache;
typedef struct {
    const uint8_t *key;
    const uint16_t *pal;
    const uint8_t *vram;
    uint32_t vram_size;
    uint32_t map_off, map_len;
    const uint8_t *ext;
} kj_g2d_bg_cache_source;
typedef struct {
    const uint8_t *key;
    const uint8_t *oam;
    const int8_t *wide_dx;
    uint32_t wide_dx_off;
    const uint16_t *pal;
    const uint8_t *ext;
    const uint8_t *vram;
} kj_g2d_obj_cache_source;

static uint64_t s_scanned;
static bool kj_bytes_same(const void *a, const void *b, size_t n) {
    s_scanned += n;
    return memcmp(a, b, n) == 0;
}
uint32_t kj_g2d_char_bytes_compared;
$EXACT
$WATCH

#define CHAR_LEN (96u * 1024u)
#define MAP_LEN 4096u
#define WATCHED 0x40000u
static uint8_t s_vram[0x80000u];
static uint8_t s_unwatched[0x10000u];
static uint8_t s_key[KJ_G2D_CACHE_KEY_BYTES], s_ext[0x2000], s_oam[0x400];
static uint16_t s_pal[256];

static void setup(kj_g2d_layer_cache *lc, kj_g2d_bg_cache_source *src) {
    memset(lc, 0, sizeof(*lc));
    memset(s_key, 0x5A, sizeof(s_key));
    memset(s_ext, 0x33, sizeof(s_ext));
    for (unsigned i = 0; i < 256u; ++i) {
        s_pal[i] = (uint16_t)(i * 3u);
    }
    src->key = s_key;
    src->pal = s_pal;
    src->vram = s_vram;
    src->vram_size = sizeof(s_vram);
    src->map_off = 0x10000u;
    src->map_len = MAP_LEN;
    src->ext = s_ext;
    kj_g2d_bg_cache_keep(lc, src, 0u, CHAR_LEN, KJ_G2D_CACHE_KEY_BYTES);
    if (!lc->valid) {
        puts("FAIL setup: cache not valid");
        exit(1);
    }
}

int main(void) {
    kj_g2d_layer_cache lc;
    kj_g2d_bg_cache_source src;
    setup(&lc, &src);
    kj_g2d_watch_init(s_vram, WATCHED);

    /* Inert by default: the watched region and a reported write change nothing. */
    s_vram[0x1000u] ^= 0x5Au;
    kj_g2d_watch_written(s_vram + 0x1000u, 16u);
    if (kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL inert: unwatched comparison accepted a changed byte");
        return 1;
    }
    s_vram[0x1000u] ^= 0x5Au;
    s_scanned = 0;
    if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL inert: unchanged bytes rejected");
        return 1;
    }
    const uint64_t baseline = s_scanned;
    if (baseline < MAP_LEN + CHAR_LEN || kj_g2d_watch_skipped_bytes != 0u) {
        printf("FAIL inert: scanned %llu skipped %lu\n",
               (unsigned long long)baseline, (unsigned long)kj_g2d_watch_skipped_bytes);
        return 1;
    }
    printf("PASS inert by default: %llu bytes scanned, 0 skipped\n",
           (unsigned long long)baseline);

    /* Opt in. First check proves the snapshot and records stamps; subsequent
     * clean checks skip the map and character byte scans. */
    kj_g2d_watch_enable(true);
    s_scanned = 0;
    if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL opt-in: first exact check rejected");
        return 1;
    }
    for (int i = 0; i < 10; ++i) {
        s_scanned = 0;
        if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
            puts("FAIL clean: watched clean range rejected");
            return 1;
        }
        if (s_scanned != 8768ull) {
            printf("FAIL clean: expected 8768 metadata bytes, got %llu\n",
                   (unsigned long long)s_scanned);
            return 1;
        }
    }
    if (kj_g2d_watch_skipped_bytes != 10u * (MAP_LEN + CHAR_LEN)) {
        printf("FAIL counter: skipped %lu, expected %lu\n",
               (unsigned long)kj_g2d_watch_skipped_bytes,
               (unsigned long)(10u * (MAP_LEN + CHAR_LEN)));
        return 1;
    }
    printf("PASS watched clean: %llu skipped bytes over 10 checks\n",
           (unsigned long long)kj_g2d_watch_skipped_bytes);

    /* A watched character write forces the exact scan and rebuild. */
    s_vram[0x1000u] ^= 0x5Au;
    kj_g2d_watch_written(s_vram + 0x1000u, 16u);
    if (kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL watched char write: dirty range read clean");
        return 1;
    }
    s_vram[0x1000u] ^= 0x5Au;
    printf("PASS watched char write: rebuild triggered\n");

    /* A watched map write also forces the rebuild. */
    if (!kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL re-record: clean range rejected");
        return 1;
    }
    s_vram[src.map_off + 16u] ^= 0x5Au;
    kj_g2d_watch_written(s_vram + src.map_off + 16u, 16u);
    if (kj_g2d_bg_cache_matches_watched(&lc, &src, KJ_G2D_CACHE_KEY_BYTES)) {
        puts("FAIL watched map write: dirty range read clean");
        return 1;
    }
    s_vram[src.map_off + 16u] ^= 0x5Au;
    printf("PASS watched map write: rebuild triggered\n");

    /* An unwatched writer (FLD3D_CI_DarkenCapturedScreen hazard) must never
     * be skipped: a range outside the watched region always compares. */
    kj_g2d_obj_cache_source osrc = {s_key, s_oam, NULL, 0u, s_pal, NULL, s_unwatched};
    kj_g2d_layer_cache olc;
    memset(&olc, 0, sizeof(olc));
    kj_g2d_obj_cache_keep(&olc, &osrc, 0u, 4096u);
    if (!kj_g2d_obj_cache_matches_watched(&olc, &osrc)) {
        puts("FAIL obj: clean unwatched range rejected");
        return 1;
    }
    s_scanned = 0;
    if (!kj_g2d_obj_cache_matches_watched(&olc, &osrc) || s_scanned < 4096u) {
        puts("FAIL obj: unwatched range was skipped");
        return 1;
    }
    s_unwatched[16u] ^= 0x5Au;
    if (kj_g2d_obj_cache_matches_watched(&olc, &osrc)) {
        puts("FAIL obj: unwatched writer went undetected");
        return 1;
    }
    puts("PASS unwatched range: always compared, dirty byte detected");
    return 0;
}
"""


def main() -> int:
    retained = (ROOT / "src/graphics/g2d/g2d_retained.c").read_text(encoding="utf-8")
    exact = "\n".join([
        function(retained, "bool kj_g2d_chars_same("),
        function(retained, "void kj_g2d_chars_keep("),
        function(retained, "static bool map_segments("),
        function(retained, "bool kj_g2d_map_matches("),
        function(retained, "void kj_g2d_map_keep("),
        function(retained, "bool kj_g2d_bg_cache_matches("),
        function(retained, "void kj_g2d_bg_cache_keep("),
        function(retained, "bool kj_g2d_obj_cache_matches("),
        function(retained, "void kj_g2d_obj_cache_keep("),
    ])
    if WATCH_BEGIN not in retained or WATCH_END not in retained:
        print("FAIL watch: adoption API is absent from g2d_retained.c")
        return 1
    watch = retained[retained.index(WATCH_BEGIN):retained.index(WATCH_END)]
    code = CODE.replace("$EXACT", exact).replace("$WATCH", watch)
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-watch-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        src = tmp / "watch.c"
        exe = tmp / "watch.exe"
        src.write_text(code, encoding="utf-8")
        result = subprocess.run([CC, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                                 "-o", str(exe), str(src)],
                                capture_output=True, text=True, check=False)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return 1
        result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(result.stdout)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
