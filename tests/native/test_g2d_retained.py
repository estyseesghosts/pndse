#!/usr/bin/env python3
"""Host tests for retained-layer validity and snapshot publication.

The exact production functions are extracted from g2d_retained.c and
kj_g2d_begin_frame() from g2d.c, then compiled against small borrowed-source
fixtures. No 3DS headers, atlas or renderer are needed.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
from string import Template

ROOT = Path(__file__).resolve().parents[2]
RETAINED = (ROOT / "src/graphics/g2d/g2d_retained.c").read_text(encoding="utf-8")
G2D = (ROOT / "src/graphics/g2d/g2d.c").read_text(encoding="utf-8")
INTERNAL = (ROOT / "src/graphics/g2d/g2d_internal.h").read_text(encoding="utf-8")
LAYERS = (ROOT / "src/graphics/g2d/g2d_layers.c").read_text(encoding="utf-8")


def function(source, signature):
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


PARTS = {
    "CHARS_SAME": function(RETAINED, "bool kj_g2d_chars_same("),
    "CHARS_KEEP": function(RETAINED, "void kj_g2d_chars_keep("),
    "SEGMENTS": function(RETAINED, "static bool map_segments("),
    "MAP_MATCH": function(RETAINED, "bool kj_g2d_map_matches("),
    "MAP_KEEP": function(RETAINED, "void kj_g2d_map_keep("),
    "BG_MATCH": function(RETAINED, "bool kj_g2d_bg_cache_matches("),
    "BG_KEEP": function(RETAINED, "void kj_g2d_bg_cache_keep("),
    "OBJ_MATCH": function(RETAINED, "bool kj_g2d_obj_cache_matches("),
    "OBJ_KEEP": function(RETAINED, "void kj_g2d_obj_cache_keep("),
    "CACHE_ALLOC": function(RETAINED, "bool kj_g2d_cache_alloc("),
    "BAND_ALLOC": function(RETAINED, "bool kj_g2d_band_alloc("),
    "EDGE_ALLOC": function(RETAINED, "bool kj_g2d_edge_alloc("),
    "RESET": function(RETAINED, "void kj_g2d_layer_cache_reset("),
    "BEGIN_FRAME": function(G2D, "void kj_g2d_begin_frame("),
}

TEST_C = Template(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime/kj_bytes.h"

#define HGSS_PROFILE_OFF
#define KJ_G2D_MAP_MAX 8192u
#define KJ_G2D_CACHE_QUADS 8192u
#define KJ_G2D_CACHE_KEY_BYTES 64u
#define KJ_G2D_EDGE_QUADS 48u

typedef struct {
    int16_t x, y;
} kj_v2d;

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

typedef struct kj_g2d_bg_cache_source {
    const uint8_t *key;
    const uint16_t *pal;
    const uint8_t *vram;
    uint32_t vram_size;
    uint32_t map_off, map_len;
    const uint8_t *ext;
} kj_g2d_bg_cache_source;

typedef struct kj_g2d_obj_cache_source {
    const uint8_t *key;
    const uint8_t *oam;
    const int8_t *wide_dx;
    uint32_t wide_dx_off;
    const uint16_t *pal;
    const uint8_t *ext;
    const uint8_t *vram;
} kj_g2d_obj_cache_source;

kj_g2d_layer_cache kj_g2d_bg_cache[2][4];
kj_g2d_layer_cache kj_g2d_obj_cache[2];
uint32_t kj_g2d_char_bytes_compared;
static bool s_fail_malloc;
static bool s_fail_linear;
static unsigned s_linear_allocs, s_linear_frees;
static size_t s_last_linear_bytes;
static unsigned s_touch_calls;
static const uint16_t *s_touched_slots[8];

void *test_malloc(size_t n) {
    if (s_fail_malloc) {
        return NULL;
    }
    return malloc(n);
}
void *test_linear_alloc(size_t n) {
    if (s_fail_linear) {
        return NULL;
    }
    ++s_linear_allocs;
    s_last_linear_bytes = n;
    return malloc(n);
}
void test_linear_free(void *p) {
    if (p != NULL) {
        ++s_linear_frees;
    }
    free(p);
}
void kj_atlas_touch(const uint16_t *slots, uint32_t count) {
    assert(s_touch_calls < 8);
    s_touched_slots[s_touch_calls++] = slots;
    (void)count;
}

/* Redirect only the extracted production helpers; the harness's own
 * test_malloc body still calls the real allocator. */
#define malloc test_malloc
$CHARS_SAME
$CHARS_KEEP
$SEGMENTS
$MAP_MATCH
$MAP_KEEP
$BG_MATCH
$BG_KEEP
$OBJ_MATCH
$OBJ_KEEP
#undef malloc
/* Redirect only the extracted storage helpers; the harness's own allocator
 * stubs still call the real allocator. */
#define linearAlloc test_linear_alloc
#define linearFree test_linear_free
$CACHE_ALLOC
$BAND_ALLOC
$EDGE_ALLOC
$RESET
#undef linearAlloc
#undef linearFree
$BEGIN_FRAME

static uint8_t s_bg_vram[0x80000];
static uint8_t s_key[KJ_G2D_CACHE_KEY_BYTES], s_oam[0x400], s_ext[0x2000];
static kj_g2d_layer_cache lc_key;
static uint16_t s_pal[256];
static int8_t s_wide_dx[128];

static void fill(void *p, size_t n, uint8_t seed) {
    uint8_t *b = p;
    for (size_t i = 0; i < n; ++i) {
        b[i] = (uint8_t)(i * 7u + seed);
    }
}

static void test_bg(void) {
    kj_g2d_layer_cache lc;
    memset(&lc, 0, sizeof(lc));
    fill(s_bg_vram, sizeof(s_bg_vram), 1);
    fill(s_key, sizeof(s_key), 2);
    fill(s_pal, sizeof(s_pal), 3);
    fill(s_ext, sizeof(s_ext), 4);
    kj_g2d_bg_cache_source src = {s_key, s_pal, s_bg_vram, 0x80000u, 0x100u, 0x800u, s_ext};
    kj_g2d_bg_cache_keep(&lc, &src, 0, 16, 16);
    assert(lc.valid && kj_g2d_bg_cache_matches(&lc, &src, 16));

    s_bg_vram[0x100] ^= 0x5A; /* a character byte the build consumed */
    assert(!kj_g2d_bg_cache_matches(&lc, &src, 16));
    s_bg_vram[0x100] ^= 0x5A;
    s_bg_vram[0x200] ^= 0x5A; /* a map byte */
    assert(!kj_g2d_bg_cache_matches(&lc, &src, 16));
    s_bg_vram[0x200] ^= 0x5A;
    ((uint8_t *)s_pal)[0] ^= 0x21; /* palette */
    assert(!kj_g2d_bg_cache_matches(&lc, &src, 16));
    ((uint8_t *)s_pal)[0] ^= 0x21;
    s_ext[0] ^= 0x11; /* extended palette */
    assert(!kj_g2d_bg_cache_matches(&lc, &src, 16));
    s_ext[0] ^= 0x11;
    assert(kj_g2d_bg_cache_matches(&lc, &src, 16));
    puts("PASS retained BG: char, map, palette and ext changes invalidate");
}

static void test_obj(void) {
    kj_g2d_layer_cache lc;
    memset(&lc, 0, sizeof(lc));
    fill(s_key, sizeof(s_key), 9);
    fill(s_oam, sizeof(s_oam), 10);
    fill(s_wide_dx, sizeof(s_wide_dx), 11);
    kj_g2d_obj_cache_source src = {s_key, s_oam, s_wide_dx, 0u, s_pal, s_ext, s_bg_vram};
    kj_g2d_obj_cache_keep(&lc, &src, 0, 16);
    assert(lc.valid && kj_g2d_obj_cache_matches(&lc, &src));

    s_oam[4] ^= 0x40;
    assert(!kj_g2d_obj_cache_matches(&lc, &src));
    s_oam[4] ^= 0x40;
    s_wide_dx[3] ^= 0x40;
    assert(!kj_g2d_obj_cache_matches(&lc, &src));
    s_wide_dx[3] ^= 0x40;
    s_bg_vram[0] ^= 0x40; /* OBJ character bytes */
    assert(!kj_g2d_obj_cache_matches(&lc, &src));
    s_bg_vram[0] ^= 0x40;
    assert(kj_g2d_obj_cache_matches(&lc, &src));
    puts("PASS retained OBJ: OAM, wide anchor and character changes invalidate");
}

static void test_failure_and_independence(void) {
    kj_g2d_layer_cache a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    kj_g2d_bg_cache_source src = {s_key, s_pal, s_bg_vram, 0x80000u, 0x100u, 0x800u, NULL};
    kj_g2d_bg_cache_keep(&a, &src, 0, 16, 16);
    s_key[0] ^= 0x33;
    kj_g2d_bg_cache_keep(&b, &src, 0, 16, 16);
    assert(a.valid && b.valid);
    s_bg_vram[0x100] ^= 0x5A;
    assert(!kj_g2d_bg_cache_matches(&a, &src, 16));
    assert(!kj_g2d_bg_cache_matches(&b, &src, 16));
    s_bg_vram[0x100] ^= 0x5A;

    memset(&a, 0, sizeof(a));
    s_fail_malloc = true;
    kj_g2d_bg_cache_keep(&a, &src, 0, 16, 16);
    assert(!a.valid); /* a failed snapshot must not publish a cache */
    s_fail_malloc = false;
    kj_g2d_bg_cache_keep(&a, &src, 0, 16, 16);
    assert(a.valid);
    puts("PASS retained caches: independent entries and failed publication");
}

static void test_key_bytes(void) {
    memset(&lc_key, 0, sizeof(lc_key));
    fill(s_key, sizeof(s_key), 21);
    kj_g2d_bg_cache_source src = {s_key, s_pal, s_bg_vram, 0x80000u, 0x100u, 0x800u, NULL};
    kj_g2d_bg_cache_keep(&lc_key, &src, 0, 16, KJ_G2D_CACHE_KEY_BYTES);
    assert(lc_key.valid && kj_g2d_bg_cache_matches(&lc_key, &src, KJ_G2D_CACHE_KEY_BYTES));
    /* Text/OBJ compare only the first 16 bytes; affine compares all 64. */
    s_key[40] ^= 0x5A;
    assert(kj_g2d_bg_cache_matches(&lc_key, &src, 16));
    assert(!kj_g2d_bg_cache_matches(&lc_key, &src, KJ_G2D_CACHE_KEY_BYTES));
    s_key[40] ^= 0x5A;
    assert(kj_g2d_bg_cache_matches(&lc_key, &src, KJ_G2D_CACHE_KEY_BYTES));
    kj_g2d_bg_cache_keep(&lc_key, &src, 0, 16, KJ_G2D_CACHE_KEY_BYTES + 1u);
    assert(!lc_key.valid); /* an oversized key can never publish a cache */
    puts("PASS retained key bytes: 16-byte text key, 64-byte affine key, oversize rejected");
}

static void test_begin_frame_touch(void) {
    memset(kj_g2d_bg_cache, 0, sizeof(kj_g2d_bg_cache));
    memset(kj_g2d_obj_cache, 0, sizeof(kj_g2d_obj_cache));
    kj_g2d_bg_cache[0][0].valid = true;
    kj_g2d_bg_cache[0][0].count = 3;
    kj_g2d_obj_cache[1].valid = true;
    kj_g2d_obj_cache[1].count = 2;
    s_touch_calls = 0;
    kj_g2d_begin_frame();
    assert(s_touch_calls == 2);
    assert(s_touched_slots[0] == kj_g2d_bg_cache[0][0].slots);
    assert(s_touched_slots[1] == kj_g2d_obj_cache[1].slots);
    puts("PASS retained slots are touched before frame allocations");
}

static void test_storage_allocation(void) {
    kj_g2d_layer_cache lc;
    memset(&lc, 0, sizeof(lc));

    s_fail_linear = true;
    assert(!kj_g2d_cache_alloc(&lc) && lc.quads == NULL);
    s_fail_linear = false;
    assert(kj_g2d_cache_alloc(&lc) && lc.quads != NULL);
    assert(s_last_linear_bytes == KJ_G2D_CACHE_QUADS * 4u * sizeof(kj_v2d));
    s_fail_linear = true;
    assert(!kj_g2d_band_alloc(&lc) && lc.band == NULL);
    s_fail_linear = false;
    assert(kj_g2d_band_alloc(&lc) && lc.band != NULL);
    s_fail_linear = true;
    assert(!kj_g2d_edge_alloc(&lc) && lc.edge == NULL);
    s_fail_linear = false;
    assert(kj_g2d_edge_alloc(&lc) && lc.edge != NULL);

    const unsigned allocs = s_linear_allocs;
    const unsigned frees = s_linear_frees;
    assert(allocs == 3u && frees == 0u);
    kj_g2d_layer_cache_reset(&lc);
    assert(s_linear_frees == frees + 3u && lc.quads == NULL && lc.band == NULL && lc.edge == NULL);
    kj_g2d_layer_cache_reset(&lc); /* repeated reset must not free twice */
    assert(s_linear_frees == frees + 3u);
    puts("PASS retained storage: failed allocation, ownership and single free");
}

int main(void) {
    test_bg();
    test_obj();
    test_failure_and_independence();
    test_key_bytes();
    test_begin_frame_touch();
    test_storage_allocation();
    puts("PASS G2D retained: all cases");
    return 0;
}
""").substitute(PARTS)


def source_checks():
    if "#define KJ_G2D_CACHE_QUADS 8192u" not in INTERNAL:
        raise SystemExit("the retained quad capacity must cover 8192 quads")
    if "kj_g2d_affine_extent_for(" not in INTERNAL or "bool kj_g2d_affine_extent_for(" not in LAYERS:
        raise SystemExit("the affine extent must be shared by the decoder and retained check")


def main():
    source_checks()
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-retained-") as tmp:
        tmp = Path(tmp)
        source = tmp / "g2d_retained_test.c"
        source.write_text(TEST_C, encoding="utf-8")
        exe = tmp / "g2d_retained_test.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                        "-I", (ROOT / "src").as_posix(), source.as_posix(), "-o", exe.as_posix()], check=True)
        subprocess.run([exe.as_posix()], check=True)


if __name__ == "__main__":
    main()
