/*
 * capture_rules_test.c: host tests for display-capture register decoding,
 * latch timing, range matching, staleness, bitmap BG decoding, VRAM display
 * mode and the frame-skip policy.
 */
#include "runtime/kj_capture_rules.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL(...)                                                                                  \
    do {                                                                                           \
        fprintf(stderr, "FAIL capture_rules: ");                                                   \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fprintf(stderr, "\n");                                                                     \
        exit(EXIT_FAILURE);                                                                        \
    } while (0)

static void expect(bool cond, const char *what) {
    if (!cond) {
        FAIL("%s", what);
    }
}

static void test_decode(void) {
    kj_capture_reg r;

    /* The two values the field fade and encounter transition arm. */
    expect(kj_capture_decode(0x80330010u, &r), "0x80330010 enabled");
    expect(r.eva == 16 && r.evb == 0, "field fade EVA 16 / EVB 0");
    expect(r.dst_bank == 3, "bank D");
    expect(r.write_ofs == 0, "write offset 0");
    expect(r.size_code == 3 && r.width == 256 && r.height == 192, "256x192");
    expect(r.src_a == 0, "composed source A");
    expect(r.src_b == 0, "VRAM source B");
    expect(r.read_ofs == 0, "read offset 0");
    expect(r.mode == 0, "source A only");
    expect(kj_capture_bytes(&r) == 0x18000u, "256x192 bytes");

    expect(kj_capture_decode(0x81330010u, &r), "0x81330010 enabled");
    expect(r.src_a == 1, "3D-only source A");
    expect(kj_capture_decode(0xC0330000u | 12u | (4u << 8), &r), "title blend");
    expect(r.mode == 2, "capture mode 2");
    expect(r.eva == 12 && r.evb == 4, "title EVA/EVB");
    expect(r.dst_bank == 3 && r.width == 256 && r.height == 192, "title geometry");
    expect(kj_capture_uses_b(&r), "mode 2 uses B");

    expect(kj_capture_decode(0x80330010u | (1u << 24) | (1u << 25) | (3u << 18) | (2u << 26) |
                                 0x1Fu | (0x1Fu << 8),
                             &r),
           "offsets and clamp");
    expect(r.src_a == 1 && r.src_b == 1, "source flags");
    expect(r.write_ofs == 0x18000u && r.read_ofs == 0x10000u, "32 KiB offset steps");
    expect(r.eva == 16 && r.evb == 16, "blend factors clamp to 16");

    expect(kj_capture_decode(0x00200000u, &r) == false, "disabled register decodes false");
    expect(kj_capture_decode(0, &r) == false, "zero register decodes false");
    {
        static const int W[4] = {128, 256, 256, 256};
        static const int H[4] = {128, 64, 128, 192};
        for (unsigned code = 0; code < 4u; ++code) {
            int w, h;
            kj_capture_dims(code, &w, &h);
            expect(w == W[code] && h == H[code], "capture size table");
        }
    }
    expect(kj_capture_decode(0x80300010u, &r) && !kj_capture_uses_b(&r), "mode 0 ignores B");
    expect(kj_capture_decode(0xA0300010u, &r) && kj_capture_uses_b(&r), "mode 1 uses B");
}

static void test_latch_timing(void) {
    kj_capture_latch latch;
    kj_frame_capture run;
    uint32_t reg = 0x80330010u;  /* composed A -> bank D */
    uint32_t reg2 = 0x81320010u; /* 3D A -> bank C */

    kj_capture_latch_init(&latch);
    expect(!kj_capture_latch_armed(&latch), "fresh latch idle");

    /* V-blank N starts: nothing pending, the enabled register stays set. */
    kj_capture_vblank_clear(&latch, &reg);
    expect((reg & KJ_CAP_ENABLE) != 0u, "no pending capture keeps enable");

    /* The publish at the end of V-blank N sees the arming and latches it,
     * but does not execute it with frame N. */
    expect(!kj_capture_latch_publish(&latch, reg, 0x60000u, 0x20000u, &run),
           "armed capture does not run in its arming frame");
    expect(run.active == 0u, "run inactive on arming publish");
    expect(kj_capture_latch_armed(&latch), "capture pending for next frame");
    expect(latch.pending_dst_lcdc_offset == 0x60000u && latch.pending_dst_size == 0x20000u,
           "destination bank latched at arming");

    /* V-blank N+1: the enable bit self-clears, then the game re-arms a new
     * capture for the frame after. */
    kj_capture_vblank_clear(&latch, &reg);
    expect((reg & KJ_CAP_ENABLE) == 0u, "enable self-clears with a pending capture");
    reg = reg2;

    /* The publish at the end of V-blank N+1 executes the OLD capture and
     * latches the NEW one for the following frame. */
    expect(kj_capture_latch_publish(&latch, reg, 0x40000u, 0x20000u, &run),
           "latched capture runs on the next publish");
    expect(run.active == 1u, "run active");
    expect(run.reg == 0x80330010u, "old register runs");
    expect(run.dst_bank == 3u && run.dst_lcdc_offset == 0x60000u && run.dst_size == 0x20000u,
           "old destination bank runs");
    expect(kj_capture_latch_armed(&latch) && latch.pending_reg == reg2,
           "new arming latched for the frame after");

    /* Next V-blank clears the new enable and, with no further arming, the
     * following publish runs the new capture and becomes idle. */
    kj_capture_vblank_clear(&latch, &reg);
    expect((reg & KJ_CAP_ENABLE) == 0u, "new enable cleared at next V-blank");
    expect(kj_capture_latch_publish(&latch, reg, 0x40000u, 0x20000u, &run), "second capture runs");
    expect(run.reg == reg2 && run.dst_bank == 2u && run.dst_lcdc_offset == 0x40000u,
           "second capture is the new one");
    expect(!kj_capture_latch_armed(&latch), "latch idle again");
    expect(!kj_capture_latch_publish(&latch, reg, 0u, 0u, &run) && run.active == 0u,
           "no capture without arming");
}

static void test_ranges_and_staleness(void) {
    const kj_capture_desc desc = {2u, 0x8000u, 0x18000u, 256, 192};

    expect(kj_capture_range_matches(&desc, 2u, 0x8000u, true, 256, 192), "exact direct range");
    expect(kj_capture_range_matches(&desc, 2u, 0x8000u, true, 256, 256),
           "256-wide consumer may read padding rows");
    expect(!kj_capture_range_matches(&desc, 1u, 0x8000u, true, 256, 192), "wrong bank");
    expect(!kj_capture_range_matches(&desc, 2u, 0u, true, 256, 192), "wrong base offset");
    expect(!kj_capture_range_matches(&desc, 2u, 0x8000u, false, 256, 192),
           "indexed does not match");
    expect(!kj_capture_range_matches(&desc, 2u, 0x8000u, true, 128, 128),
           "consumer width must match capture width");
    {
        const kj_capture_desc narrow = {2u, 0x8000u, 0x8000u, 128, 128};
        expect(!kj_capture_range_matches(&narrow, 2u, 0x8000u, true, 128, 256),
               "narrow capture does not promise rows past its height");
        expect(kj_capture_range_matches(&narrow, 2u, 0x8000u, true, 128, 128),
               "narrow capture within its height");
    }
    {
        const kj_capture_desc empty = {2u, 0x8000u, 0u, 256, 192};
        expect(!kj_capture_range_matches(&empty, 2u, 0x8000u, true, 256, 192), "empty range");
    }

    /* Staleness: only a write after the capture stamp invalidates it. */
    expect(!kj_capture_stale(10u, 10u), "equal stamp is fresh");
    expect(!kj_capture_stale(10u, 9u), "older write is fresh");
    expect(!kj_capture_stale(10u, 0u), "no write is fresh");
    expect(kj_capture_stale(10u, 11u), "later write is stale");
    expect(!kj_capture_stale(10u, 0xFFFFFFFFu), "unwatched is not proven stale");
    expect(!kj_range_written_since(10u, 10u), "range equal stamp unchanged");
    expect(kj_range_written_since(11u, 10u), "range later write changed");
    expect(!kj_range_written_since(0xFFFFFFFFu, 10u), "unwatched range unchanged");
}

/* Motion blur: every frame arms the same capture again. */
static void test_repeating_capture(void) {
    const uint32_t blur = 0xC0330000u | (4u << 8) | 12u;
    kj_capture_latch latch;
    kj_frame_capture run;

    kj_capture_latch_init(&latch);
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(kj_capture_latch_needs_picture(&latch), "a one-shot capture needs its picture");
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(run.active && kj_capture_latch_needs_picture(&latch), "and so does the next one-shot");

    kj_capture_latch_set_repeats(&latch, true);
    expect(kj_capture_latch_needs_picture(&latch), "the first repeating capture must run");
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(run.active && !kj_capture_latch_needs_picture(&latch), "later ones may be dropped");
    kj_capture_latch_set_repeats(&latch, true);
    expect(!kj_capture_latch_needs_picture(&latch), "saying it again changes nothing");
    kj_capture_latch_publish(&latch, blur, 0x60000u, 0x20000u, &run);
    expect(run.active && run.reg == blur, "a dropped capture leaves the next one latched");

    kj_capture_latch_set_repeats(&latch, false);
    expect(kj_capture_latch_needs_picture(&latch), "one-shots are protected again afterwards");
    kj_capture_latch_publish(&latch, 0u, 0x60000u, 0x20000u, &run);
    expect(!kj_capture_latch_needs_picture(&latch), "nothing armed needs no picture");
}

static void test_skip_policy(void) {
    expect(!kj_capture_skip_picture(true, 5u, false, false, 4u), "armed capture never skipped");
    expect(!kj_capture_skip_picture(true, 5u, false, true, 4u), "armed capture beats every rule");
    expect(!kj_capture_skip_picture(true, 0u, true, false, 0u), "armed capture not skipped");

    expect(!kj_capture_skip_picture(false, 1u, false, false, 2u), "one refresh behind keeps");
    expect(kj_capture_skip_picture(false, 2u, false, false, 2u), "two refreshes behind skips");
    expect(!kj_capture_skip_picture(false, 2u, true, false, 2u), "never two skips in a row");
    expect(!kj_capture_skip_picture(false, 2u, false, true, 2u), "scripts keep every picture");
    expect(!kj_capture_skip_picture(false, 0u, false, false, 2u), "2x does not auto-skip");
    expect(kj_capture_skip_picture(false, 0u, false, false, 3u), "4x skips");
    expect(!kj_capture_skip_picture(false, 0u, true, false, 3u), "4x still never twice in a row");
}

static void test_bitmap_decode(void) {
    kj_bitmap_bg_info info;

    /* Field fade: mode 5 BG2, 256x256 direct colour at base 0. */
    kj_bitmap_bg_decode(0x4084u, 5, 2, 0, 0x80000u, &info);
    expect(info.bitmap && info.supported && info.direct && !info.wrap, "mode5 direct bitmap");
    expect(info.width == 256 && info.height == 256 && info.base_ofs == 0u && info.bytes == 131072u,
           "mode5 geometry");

    /* 8-bit indexed 256x256 with wrap and a non-zero screen base. */
    kj_bitmap_bg_decode((uint16_t)(0x4000u | 0x0000u | 0x0080u | (1u << 13) | (3u << 8)), 5, 3, 0,
                        0x80000u, &info);
    expect(info.bitmap && info.supported && !info.direct && info.wrap, "indexed bitmap wrap");
    expect(info.width == 256 && info.height == 256 && info.base_ofs == 0xC000u &&
               info.bytes == 65536u,
           "indexed base and bytes");

    /* 512x512 direct is engine A only; engine B's 128 KiB BG VRAM cannot hold it. */
    kj_bitmap_bg_decode(0xC084u, 5, 2, 0, 0x80000u, &info);
    expect(info.bitmap && info.supported && info.direct, "512x512 direct engine A");
    kj_bitmap_bg_decode(0xC084u, 5, 2, 1, 0x20000u, &info);
    expect(info.bitmap && !info.supported, "512x512 direct engine B unsupported");
    kj_bitmap_bg_decode(0x0080u, 5, 2, 1, 0x20000u, &info);
    expect(info.bitmap && info.supported && info.width == 128 && info.height == 128,
           "128x128 indexed engine B");
    /* Out of range base or size. */
    kj_bitmap_bg_decode((uint16_t)(0x4084u | (31u << 8)), 5, 2, 0, 0x80000u, &info);
    expect(info.bitmap && !info.supported, "bitmap past engine BG VRAM");
    /* Non-extended slots and the tile-colour bit. */
    kj_bitmap_bg_decode(0x4084u, 4, 2, 0, 0x80000u, &info);
    expect(!info.bitmap, "mode 4 BG2 is affine, not bitmap");
    kj_bitmap_bg_decode(0x4004u, 5, 2, 0, 0x80000u, &info);
    expect(!info.bitmap, "bit 7 clear is extended affine, not bitmap");
    kj_bitmap_bg_decode(0x4084u, 3, 3, 0, 0x80000u, &info);
    expect(info.bitmap && info.supported, "mode 3 BG3 bitmap");
}

static void test_vram_display(void) {
    kj_vram_display_info v;

    kj_vram_display_decode((2u << 16) | (3u << 18), 0, &v);
    expect(v.vram_display && !v.main_memory && v.bank == 3, "mode 2 bank D");
    kj_vram_display_decode(2u << 16, 1, &v);
    expect(!v.vram_display && !v.main_memory, "engine B has no VRAM display");
    kj_vram_display_decode(3u << 16, 0, &v);
    expect(!v.vram_display && v.main_memory, "mode 3 is main-memory display");
    kj_vram_display_decode(1u << 16, 0, &v);
    expect(!v.vram_display && !v.main_memory, "mode 1 is graphics display");
}

static void test_bg_bank(void) {
    kj_vram_bank banks[9];
    uint8_t bank = 0;
    uint32_t ofs = 0;

    memset(banks, 0, sizeof(banks));
    banks[3].enabled = 1;
    banks[3].mst = 1;
    banks[3].ofs = 0;
    expect(kj_capture_bg_bank(0u, 0x20000u, banks, &bank, &ofs), "bank D as BG slot 0");
    expect(bank == 3u && ofs == 0u, "bank D resolves");
    expect(kj_capture_bg_bank(0x18000u, 0x8000u, banks, &bank, &ofs), "inside bank D");
    expect(bank == 3u && ofs == 0x18000u, "offset within bank D");
    expect(!kj_capture_bg_bank(0x20000u, 0x100u, banks, &bank, &ofs), "past bank D");
    banks[1].enabled = 1;
    banks[1].mst = 1;
    banks[1].ofs = 1;
    expect(kj_capture_bg_bank(0x20000u, 0x20000u, banks, &bank, &ofs), "bank B OFS 1");
    expect(bank == 1u && ofs == 0u, "bank B resolves at slot 1");
    banks[3].enabled = 0;
    expect(!kj_capture_bg_bank(0u, 0x100u, banks, &bank, &ofs), "disabled bank not mapped");
}

int main(void) {
    test_decode();
    test_latch_timing();
    test_ranges_and_staleness();
    test_repeating_capture();
    test_skip_policy();
    test_bitmap_decode();
    test_vram_display();
    test_bg_bank();
    puts("PASS capture_rules: decode, latch timing, ranges, staleness, skip, bitmaps");
    return EXIT_SUCCESS;
}
