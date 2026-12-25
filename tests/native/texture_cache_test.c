/* Native regression tests for the DS 3D texture cache (cleanup task 2).
 *
 * textures.c is included with a fake citro3d so the real decode and cache
 * logic runs against a plain CPU buffer. No 3DS services or game assets are
 * needed. Build through tests/native/test_textures.py.
 *
 * The tests cover:
 *   - an indexed texture whose palette changes;
 *   - a format-5 texture whose only change is referenced palette data;
 *   - a format-5 texture whose compressed index data changes;
 *   - an unmapped palette bank that becomes available again;
 *   - a failed refresh that must keep the previously decoded image.
 * Every recovered decode is compared byte-for-byte with a cache-free decode.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include SOURCE
#include "nitro_port_gx3d.h"

/* Display capture is not part of this fixture: no bank has a capture result. */
C3D_Tex *kj_capture_texture(uint8_t bank, uint32_t base_ofs, bool direct_fmt, int consumer_width,
                            int consumer_height) {
    (void)bank;
    (void)base_ofs;
    (void)direct_fmt;
    (void)consumer_width;
    (void)consumer_height;
    return NULL;
}

#ifndef HGSS_PROFILE_OFF
/* The fixture does not link perf.c; the counters are plain storage here. */
uint32_t kj_perf_counts[KJ_COUNT_COUNT];
#endif

static unsigned s_logged;

void kj_log(const char *fmt, ...) {
    assert(strstr(fmt, "[texwatch] MISMATCH") != NULL);
    ++s_logged;
}

bool C3D_TexInit(C3D_Tex *tex, u16 width, u16 height, GPU_TEXCOLOR fmt) {
    const size_t bytes = (size_t)width * height * (fmt == GPU_RGBA8 ? 4u : 2u);
    tex->data = malloc(bytes);
    if (tex->data == NULL) {
        return false;
    }
    memset(tex->data, 0xCD, bytes); /* a partial decode leaves sentinels */
    tex->width = width;
    tex->height = height;
    tex->fmt = fmt;
    return true;
}

void C3D_TexDelete(C3D_Tex *tex) {
    free(tex->data);
    tex->data = NULL;
}

void C3D_TexSetFilter(C3D_Tex *tex, GPU_TEXTURE_FILTER mag, GPU_TEXTURE_FILTER min) {
    (void)tex;
    (void)mag;
    (void)min;
}

/* One 0xA4000-byte block behaves like the mapped LCDC VRAM view. */
static uint8_t s_vram[0xA4000];
static kj_ds_memory s_mem;
static kj_frame_input s_in;

static void set_bank(int index, bool enabled, uint32_t offset, uint8_t mst, uint8_t ofs) {
    s_in.banks[index].lcdc_offset = offset;
    s_in.banks[index].size = 0x20000;
    s_in.banks[index].enabled = enabled;
    s_in.banks[index].mst = mst;
    s_in.banks[index].ofs = ofs;
}

static void setup(void) {
    memset(s_vram, 0, sizeof(s_vram));
    memset(&s_mem, 0, sizeof(s_mem));
    memset(&s_in, 0, sizeof(s_in));
    s_mem.lcdc_vram = s_vram;
    s_in.mem = &s_mem;
    /* Bank A -> texture slot 0, bank B -> texture slot 1. */
    set_bank(0, true, 0x00000, 3, 0);
    set_bank(1, true, 0x20000, 3, 1);
    /* Bank E -> palette slots 0-3. */
    set_bank(4, true, 0x40000, 3, 0);
    kj_tex_init();
    kj_tex_begin_frame(&s_in);
}

static void next_frame(void) {
    kj_tex_begin_frame(&s_in);
}

static uint32_t tex_param(unsigned fmt, unsigned log2_w, unsigned log2_h, uint32_t addr) {
    return (fmt << 26) | (log2_w << 20) | (log2_h << 23) | ((addr >> 3) & 0xFFFFu);
}

static size_t tex_bytes(const C3D_Tex *tex) {
    return (size_t)tex->width * tex->height * (tex->fmt == GPU_RGBA8 ? 4u : 2u);
}

/* Decode from an empty cache and require it to match the cached image.
 * `tex` is invalid after this call. */
static void assert_matches_clean(C3D_Tex *tex, uint32_t param, uint32_t pltt) {
    const size_t bytes = tex_bytes(tex);
    uint8_t *got = malloc(bytes);
    assert(got != NULL);
    memcpy(got, tex->data, bytes);

    kj_tex_exit();
    next_frame();
    C3D_Tex *clean = kj_tex_get(param, pltt);
    assert(clean != NULL);
    assert(tex_bytes(clean) == bytes);
    if (memcmp(got, clean->data, bytes) != 0) {
        fprintf(stderr, "cached decode differs from a clean decode\n");
        assert(0);
    }
    free(got);
}

static void fill_indexed(void) {
    /* 8x8, format 3 (16-colour): 32 texel bytes, 16 palette entries. */
    for (unsigned i = 0; i < 32; ++i) {
        s_vram[i] = (uint8_t)(i * 0x11u);
    }
    for (unsigned i = 0; i < 16; ++i) {
        const uint16_t colour = (uint16_t)(i | (i << 5) | ((15u - i) << 10));
        s_vram[0x40000 + i * 2] = (uint8_t)colour;
        s_vram[0x40000 + i * 2 + 1] = (uint8_t)(colour >> 8);
    }
}

static void fill_compressed(void) {
    /* 8x8, format 5: 16 texel bytes, 8 index bytes. All blocks select
     * palette offset 0; mode 0 is 3-colour + transparent texel 3. */
    for (unsigned i = 0; i < 16; ++i) {
        s_vram[i] = (uint8_t)(0x1Bu * (i + 1u));
    }
    memset(s_vram + 0x20000, 0, 8);
    for (unsigned i = 0; i < 4; ++i) {
        const uint16_t colour = (uint16_t)((i * 7u) | ((i * 3u) << 5) | ((15u - i) << 10));
        s_vram[0x40000 + i * 2] = (uint8_t)colour;
        s_vram[0x40000 + i * 2 + 1] = (uint8_t)(colour >> 8);
    }
}

static void test_indexed_palette_change(void) {
    setup();
    fill_indexed();
    const uint32_t param = tex_param(3, 0, 0, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    const size_t bytes = tex_bytes(tex);
    uint8_t *before = malloc(bytes);
    assert(before != NULL);
    memcpy(before, tex->data, bytes);

    s_vram[0x40000] ^= 0x1F; /* palette entry 0 red changes */
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert(memcmp(before, tex->data, bytes) != 0);
    free(before);
    assert_matches_clean(tex, param, 0);
    printf("PASS indexed palette change reconverted\n");
}

static void test_compressed_palette_only_change(void) {
    setup();
    fill_compressed();
    const uint32_t param = tex_param(5, 0, 0, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    const size_t bytes = tex_bytes(tex);
    uint8_t *before = malloc(bytes);
    assert(before != NULL);
    memcpy(before, tex->data, bytes);

    /* Only the referenced 8-byte palette range changes. */
    s_vram[0x40000] ^= 0x1F;
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert(memcmp(before, tex->data, bytes) != 0);
    free(before);
    assert_matches_clean(tex, param, 0);
    printf("PASS format-5 palette-only change reconverted\n");
}

static void test_compressed_index_change(void) {
    setup();
    fill_compressed();
    const uint32_t param = tex_param(5, 0, 0, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    const size_t bytes = tex_bytes(tex);
    uint8_t *before = malloc(bytes);
    assert(before != NULL);
    memcpy(before, tex->data, bytes);

    s_vram[0x20000] ^= 0x01; /* block 0 texel 0 index */
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert(memcmp(before, tex->data, bytes) != 0);
    free(before);
    assert_matches_clean(tex, param, 0);
    printf("PASS format-5 index change reconverted\n");
}

static void test_unmapped_palette_keeps_image_then_recovers(void) {
    setup();
    fill_compressed();
    const uint32_t param = tex_param(5, 0, 0, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    const size_t bytes = tex_bytes(tex);
    uint8_t *before = malloc(bytes);
    assert(before != NULL);
    memcpy(before, tex->data, bytes);

    s_in.banks[4].enabled = false;
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL); /* keep the known-good image while unavailable */
    assert(memcmp(before, tex->data, bytes) == 0);
    free(before);

    s_in.banks[4].enabled = true;
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert_matches_clean(tex, param, 0);
    printf("PASS unmapped palette bank keeps the old image and recovers\n");
}

static void test_failed_refresh_then_success(void) {
    setup();
    fill_compressed();
    const uint32_t param = tex_param(5, 0, 0, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    const size_t bytes = tex_bytes(tex);
    uint8_t *before = malloc(bytes);
    assert(before != NULL);
    memcpy(before, tex->data, bytes);

    /* New source, but the palette range is unavailable: the refresh must
     * not publish a half-updated shadow or texture. */
    s_vram[0] ^= 0xFF;
    s_in.banks[4].enabled = false;
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert(memcmp(before, tex->data, bytes) == 0);

    /* Palette returns: the pending source change is decoded now. */
    s_in.banks[4].enabled = true;
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert(memcmp(before, tex->data, bytes) != 0);
    free(before);
    assert_matches_clean(tex, param, 0);
    printf("PASS failed refresh kept the old image, later refresh succeeded\n");
}

static void test_new_entry_requires_palette(void) {
    setup();
    fill_compressed();
    const uint32_t param = tex_param(5, 0, 0, 0);

    s_in.banks[4].enabled = false;
    next_frame();
    assert(kj_tex_get(param, 0) == NULL);

    s_in.banks[4].enabled = true;
    next_frame();
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL);
    assert_matches_clean(tex, param, 0);
    printf("PASS a new entry waits for its palette bank\n");
}

/* With the memory watched, an unwritten texture is not read again except for
 * the spot check; reported writes show at once, unreported ones when the spot
 * check reaches them. */
static void test_watched_memory(void) {
    enum { TEXEL_BYTES = 128 * 128 / 2, LINES = TEXEL_BYTES / 32 };
    static const uint32_t written[] = {TEXEL_BYTES - 1u, 0x40000u};
    static uint8_t image[128 * 128 * 2];

    setup();
    fill_indexed();
    kj_vram_watch_init(s_vram, sizeof(s_vram));
    const uint32_t param = tex_param(3, 4, 4, 0);
    C3D_Tex *tex = kj_tex_get(param, 0);
    assert(tex != NULL && tex_bytes(tex) == sizeof(image));
    next_frame();
    assert(kj_tex_get(param, 0) == tex); /* compared in full: known from here */

    /* Reported: a texel in the last unit, then the palette. */
    for (unsigned i = 0; i < 2; ++i) {
        memcpy(image, tex->data, sizeof(image));
        s_vram[written[i]] ^= 0x1Fu;
        NitroPort_TexMemoryWritten(&s_vram[written[i]], 1);
        next_frame();
        tex = kj_tex_get(param, 0);
        assert(memcmp(image, tex->data, sizeof(image)) != 0);
        next_frame();
        tex = kj_tex_get(param, 0);
    }
    assert(s_logged == 0);

    /* A write in the unit after the texture leaves the texture known. */
    NitroPort_TexMemoryWritten(&s_vram[TEXEL_BYTES], 1024);
    memcpy(image, tex->data, sizeof(image));
    s_vram[TEXEL_BYTES - 1u] ^= 0x33u; /* not reported */
    next_frame();
    tex = kj_tex_get(param, 0);
    assert(memcmp(image, tex->data, sizeof(image)) == 0);
    for (unsigned i = 0; i < LINES; ++i) {
        next_frame();
        tex = kj_tex_get(param, 0);
    }
    assert(s_logged == 1);
    assert(memcmp(image, tex->data, sizeof(image)) != 0);
    kj_vram_watch_init(NULL, 0);
    assert_matches_clean(tex, param, 0);
    printf("PASS watched texture memory: reported writes show, unreported ones are found\n");
}

#ifndef HGSS_PROFILE_OFF
/* The counter is logical bytes compared, not bytes copied or an estimate of
 * memcmp's early exits. Map all six slots so the expected totals are exact. */
static void compressed_frame(void) {
    next_frame();
    assert(kj_tex_get(tex_param(5, 0, 0, 0), 0) != NULL);
}

static void test_palette_accounting(void) {
    setup();
    fill_compressed();
    set_bank(5, true, 0x60000, 3, 2); /* palette slot 4 */
    set_bank(6, true, 0x80000, 3, 3); /* palette slot 5 */
    compressed_frame();
    kj_tex_stats s;
    kj_tex_take_stats(&s); /* drain population without resetting the cache */

    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 6u * 0x4000u);
    assert(s.palette_bytes_copied == 0);
    assert(s.palette_generation_bumps == 0);

    for (int i = 0; i < 6; ++i) {
        compressed_frame();
        kj_tex_take_stats(&s);
        assert(s.palette_bytes_compared == 6u * 0x4000u);
        assert(s.palette_generation_bumps == 0);
    }

    s_vram[0x40000] ^= 0x40; /* one mapped slot changes */
    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 6u * 0x4000u);
    assert(s.palette_bytes_copied == 0x4000u);
    assert(s.palette_generation_bumps == 1);

    s_in.banks[4].enabled = false; /* slots 0-3 unmapped, 4-5 still mapped */
    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 2u * 0x4000u);
    assert(s.palette_bytes_copied == 0);
    assert(s.palette_generation_bumps == 1);

    s_in.banks[4].enabled = true; /* initial snapshots, not comparisons */
    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 2u * 0x4000u);
    assert(s.palette_bytes_copied == 4u * 0x4000u);
    assert(s.palette_generation_bumps == 1);

    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 6u * 0x4000u);
    assert(s.palette_bytes_copied == 0);
    assert(s.palette_generation_bumps == 0);
    printf("PASS palette bytes compared/copied and generation bumps\n");
}

/* Frames whose textures carry their own palette shadow must not read palette
 * memory wholesale, and a change made during them must still reach the next
 * format-5 use. */
static void test_palette_compare_is_on_demand(void) {
    setup();
    fill_compressed();
    compressed_frame();
    compressed_frame();
    kj_tex_stats s;
    kj_tex_take_stats(&s);

    for (int i = 0; i < 3; ++i) {
        next_frame();
        assert(kj_tex_get(tex_param(3, 0, 0, 0), 0) != NULL);
        s_vram[0x40000] ^= 0x1F;
    }
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 0);
    assert(s.palette_generation_bumps == 0);

    compressed_frame();
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 4u * 0x4000u);
    assert(s.palette_generation_bumps == 1);

    /* Several format-5 uses in one frame share one comparison. */
    compressed_frame();
    assert(kj_tex_get(tex_param(5, 0, 0, 8), 0) != NULL);
    assert(kj_tex_get(tex_param(5, 0, 0, 0), 0) != NULL);
    kj_tex_take_stats(&s);
    assert(s.palette_bytes_compared == 4u * 0x4000u);
    printf("PASS palette memory is compared only for format-5 textures\n");
}
#endif

#ifndef HGSS_PROFILE_OFF
static uint32_t live_format5_entries(void) {
    uint32_t n = 0;
    for (int i = 0; i < CACHE_ENTRIES; ++i) {
        if (s_cache[i].used && s_cache[i].fmt == 5) {
            ++n;
        }
    }
    return n;
}

static void test_format5_occupancy(void) {
    setup();
    fill_compressed();
    kj_tex_stats s;
    kj_tex_take_stats(&s);
    assert(s.format5_entries == 0);

    for (uint32_t i = 0; i < 4u; ++i) {
        assert(kj_tex_get(tex_param(5, 0, 0, i * 8u), 0) != NULL);
    }
    kj_tex_take_stats(&s);
    assert(s.format5_entries == 4u && s.format5_entries == live_format5_entries());

    /* A second take with no intervening frame keeps the snapshot and clears
     * only the cumulative window counters. */
    kj_tex_take_stats(&s);
    assert(s.format5_entries == 4u);
    assert(s.uploads == 0 && s.palette_generation_bumps == 0);

    /* Overflow the 384-entry table and then replace an existing entry. */
    for (uint32_t i = 4u; i < 400u; ++i) {
        (void)kj_tex_get(tex_param(5, 0, 0, i * 8u), 0);
    }
    kj_tex_take_stats(&s);
    assert(s.format5_entries == live_format5_entries());
    assert(s.format5_entries <= CACHE_ENTRIES);
    (void)kj_tex_get(tex_param(5, 0, 0, 8u), 0);
    kj_tex_take_stats(&s);
    assert(s.format5_entries == live_format5_entries());
    printf("PASS format-5 occupancy matches the cache and survives a second take\n");
}
#endif

int main(void) {
    test_indexed_palette_change();
    test_compressed_palette_only_change();
    test_compressed_index_change();
    test_unmapped_palette_keeps_image_then_recovers();
    test_failed_refresh_then_success();
    test_new_entry_requires_palette();
    test_watched_memory();
#ifndef HGSS_PROFILE_OFF
    test_palette_accounting();
    test_palette_compare_is_on_demand();
    test_format5_occupancy();
#endif
    printf("PASS texture cache: all cases\n");
    return 0;
}
