#!/usr/bin/env python3
"""Regression for wrapped BG-map invalidation (cleanup-3 Task 03).

Compiles the real text_map_range() from g2d.c and the real snapshot helpers
from g2d_retained.c against a small VRAM model. A second, deliberately legacy
variant uses the old truncated single-segment comparison; it must miss a
change in the wrapped part of a map, while the production variant detects it.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
from string import Template

ROOT = Path(__file__).resolve().parents[2]
G2D = (ROOT / "src/graphics/g2d/g2d.c").read_text(encoding="utf-8")
RETAINED = (ROOT / "src/graphics/g2d/g2d_retained.c").read_text(encoding="utf-8")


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


RANGE = function(G2D, "static void text_map_range(")
SEGMENTS = function(RETAINED, "static bool map_segments(")
MATCH = function(RETAINED, "bool kj_g2d_map_matches(")
KEEP = function(RETAINED, "void kj_g2d_map_keep(")

TEST_C = Template(r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "runtime/kj_bytes.h"

#define HGSS_PROFILE_OFF
#define KJ_G2D_MAP_MAX 8192u

typedef struct {
    uint8_t regs[0x100];
    uint32_t dispcnt;
    int engine;
    const uint8_t *bg_vram;
    uint32_t bg_vram_size;
} span;
typedef span kj_g2d_span;

typedef struct {
    bool valid;
    uint8_t map[KJ_G2D_MAP_MAX];
    uint32_t map_off, map_len;
} cache;
typedef cache kj_g2d_layer_cache;

static uint8_t vram[0x80000];
static int failures;

static inline uint16_t r16(const uint8_t *regs, unsigned off) {
    return (uint16_t)(regs[off] | (regs[off + 1] << 8));
}

#define CHECK(cond, label)                                                        \
    do {                                                                          \
        if (!(cond)) {                                                            \
            printf("FAIL %s\n", label);                                            \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

/* ---- real production code under test ---- */
$RANGE

#ifdef LEGACY
/* The old behaviour: truncate the tracked length at the VRAM boundary. */
static bool map_matches(const cache *lc, const uint8_t *p, uint32_t size,
                        uint32_t off, uint32_t len) {
    uint32_t tracked = off + len > size ? size - off : len;
    return lc->map_len == tracked && memcmp(lc->map, p + off, tracked) == 0;
}
static void map_keep(cache *lc, const uint8_t *p, uint32_t size, uint32_t off,
                     uint32_t len) {
    uint32_t tracked = off + len > size ? size - off : len;
    lc->map_off = off;
    lc->map_len = tracked;
    memcpy(lc->map, p + off, tracked);
}
#else
$SEGMENTS
$MATCH
$KEEP
#define map_matches kj_g2d_map_matches
#define map_keep kj_g2d_map_keep
#endif

static void set_map(span *c, unsigned scr_blocks, unsigned size_code, uint32_t dispcnt) {
    const uint16_t cnt = (uint16_t)((size_code << 14) | ((scr_blocks & 31u) << 8));
    memset(c, 0, sizeof(*c));
    c->regs[0x08] = (uint8_t)(cnt & 0xffu);
    c->regs[0x09] = (uint8_t)(cnt >> 8);
    c->dispcnt = dispcnt;
    c->engine = 0;
    c->bg_vram = vram;
    c->bg_vram_size = 0x80000u;
}

static void fill_vram(void) {
    for (uint32_t i = 0; i < sizeof(vram); ++i) {
        vram[i] = (uint8_t)(i * 7u + 3u);
    }
}

static void check_snapshot(span *c, cache *lc, uint32_t off, uint32_t len,
                           const char *label) {
    memset(lc, 0, sizeof(*lc));
    lc->valid = true;
    map_keep(lc, vram, c->bg_vram_size, off, len);
    CHECK(lc->map_off == off && lc->map_len == len, "snapshot length");
    CHECK(map_matches(lc, vram, c->bg_vram_size, off, len), "unchanged snapshot");
    (void)label;
}

int main(void) {
    span c;
    cache lc;
    uint32_t off, len;
    fill_vram();

    /* The documented failing state: 8 KiB map at 0x7F800 wraps 0x1800 bytes. */
    set_map(&c, 31u, 3u, 7u << 27);
    text_map_range(&c, 0, &off, &len);
    CHECK(off == 0x7F800u && len == 0x2000u, "logical wrapped range");
    check_snapshot(&c, &lc, off, len, "wrapped");

    vram[0] ^= 0x5Au; /* consumed through the decoder's & mask */
    CHECK(!map_matches(&lc, vram, c.bg_vram_size, off, len), "wrapped segment change");
    vram[0] ^= 0x5Au;
    CHECK(map_matches(&lc, vram, c.bg_vram_size, off, len), "wrapped restored");

    vram[off + 0x100u] ^= 0x21u; /* first segment */
    CHECK(!map_matches(&lc, vram, c.bg_vram_size, off, len), "first segment change");
    vram[off + 0x100u] ^= 0x21u;

    /* Non-wrapping sizes and the exact end-of-VRAM boundary. */
    set_map(&c, 0u, 0u, 0);
    text_map_range(&c, 0, &off, &len);
    CHECK(off == 0 && len == 0x800u, "2 KiB range");
    check_snapshot(&c, &lc, off, len, "2 KiB");
    set_map(&c, 0u, 1u, 0);
    text_map_range(&c, 0, &off, &len);
    CHECK(len == 0x1000u, "4 KiB range");
    check_snapshot(&c, &lc, off, len, "4 KiB");
    set_map(&c, 31u, 2u, 7u << 27);
    text_map_range(&c, 0, &off, &len);
    CHECK(off == 0x7F800u && len == 0x1000u, "4 KiB at end");
    check_snapshot(&c, &lc, off, len, "4 KiB end");
    vram[0x7FFFFu] ^= 0x11u;
    CHECK(!map_matches(&lc, vram, c.bg_vram_size, off, len), "last byte change");
    vram[0x7FFFFu] ^= 0x11u;

    /* One invalidation, one rebuild, then reuse on the following frame. */
    set_map(&c, 31u, 3u, 7u << 27);
    text_map_range(&c, 0, &off, &len);
    memset(&lc, 0, sizeof(lc));
    lc.valid = true;
    int reused = 0, rebuilt = 0;
    for (int frame = 0; frame < 4; ++frame) {
        if (frame == 2) {
            vram[0] ^= 0x77u;
        }
        if (lc.map_off == off && lc.map_len == len &&
            map_matches(&lc, vram, c.bg_vram_size, off, len)) {
            ++reused;
        } else {
            map_keep(&lc, vram, c.bg_vram_size, off, len);
            ++rebuilt;
        }
    }
    CHECK(reused == 2 && rebuilt == 2, "invalidate once, then reuse");

    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    puts("PASS wrapped map: exact two-segment snapshot and comparison");
    return 0;
}
""").substitute(RANGE=RANGE, SEGMENTS=SEGMENTS, MATCH=MATCH, KEEP=KEEP)


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-wrapped-map-") as tmp:
        tmp = Path(tmp)
        source = tmp / "wrapped_map_test.c"
        source.write_text(TEST_C, encoding="utf-8")
        results = {}
        for label, defines in (("legacy", ["-DLEGACY"]), ("production", [])):
            exe = tmp / f"wrapped_map_{label}.exe"
            subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", *defines,
                            "-I", (ROOT / "src").as_posix(), source.as_posix(), "-o", exe.as_posix()], check=True)
            proc = subprocess.run([exe.as_posix()], text=True, capture_output=True)
            results[label] = (proc.returncode, proc.stdout + proc.stderr)
        if results["legacy"][0] == 0:
            raise SystemExit("legacy oracle accepted the wrapped change; test is not sensitive")
        if "wrapped segment change" not in results["legacy"][1]:
            raise SystemExit("legacy oracle failed for the wrong reason:\n" + results["legacy"][1])
        print("legacy oracle:", results["legacy"][1].strip(), flush=True)
        if results["production"][0] != 0:
            raise SystemExit("production comparison failed:\n" + results["production"][1])
        print(results["production"][1].strip(), flush=True)


if __name__ == "__main__":
    main()
