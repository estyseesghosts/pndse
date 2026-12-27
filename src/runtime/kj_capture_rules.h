/*
 * kj_capture_rules.h: DS display-capture registers, latch timing, source ranges
 * and bitmap background decoding, as plain functions.
 *
 * Everything here is arithmetic on register values and bank descriptors:
 * no GPU, no libctru, no file or frame state. The GPU side (capture.c),
 * the frame bridge (runtime/kj_frame.c), the 3D texture cache and the 2D
 * bitmap path all call these, and the host tests exercise them directly.
 */
#ifndef KJ_CAPTURE_RULES_H
#define KJ_CAPTURE_RULES_H

#include "kj_bridge.h"

#include <stdbool.h>
#include <stdint.h>

/* DISPCAPCNT fields (GBATEK "DS Video Capture", 4000064h). */
#define KJ_CAP_ENABLE 0x80000000u
#define KJ_CAP_SIZE_128X128 0u
#define KJ_CAP_SIZE_256X64 1u
#define KJ_CAP_SIZE_256X128 2u
#define KJ_CAP_SIZE_256X192 3u
/* Both VRAM offsets step in 32 KiB quarters of the 128 KiB bank: the field
 * is in halfwords in the SDK's naming (which is why some notes call them
 * 16 KiB units); 0x8000 bytes is 0x4000 halfwords. */
#define KJ_CAP_OFFSET_STEP 0x8000u
#define KJ_CAP_BANK_BYTES 0x20000u
#define KJ_CAP_BANK_COUNT 4u /* A..D */

/* One decoded DISPCAPCNT value. */
typedef struct kj_capture_reg {
    uint32_t raw;
    uint32_t eva; /* 0..16, clamped */
    uint32_t evb; /* 0..16, clamped */
    uint32_t dst_bank;
    uint32_t write_ofs; /* bytes within the 128 KiB bank */
    uint32_t size_code;
    int width;
    int height;
    uint32_t src_a;    /* 0 graphics screen (BG+3D+OBJ), 1 3D screen only */
    uint32_t src_b;    /* 0 VRAM bank (DISPCNT 18-19), 1 main memory FIFO */
    uint32_t read_ofs; /* bytes within the 128 KiB bank */
    uint32_t mode;     /* 0 A, 1 B, 2/3 A+B blended */
} kj_capture_reg;

/* False when the enable bit is clear (nothing armed). */
bool kj_capture_decode(uint32_t raw, kj_capture_reg *out);
void kj_capture_dims(unsigned size_code, int *width, int *height);
/* Bytes one capture writes (width * height * 2, direct colour). */
uint32_t kj_capture_bytes(const kj_capture_reg *reg);
/* True when the mode needs source B / blends it. */
bool kj_capture_uses_b(const kj_capture_reg *reg);

/*
 * Latch timing. A capture armed during V-blank N writes the picture drawn
 * during frame N+1. The publish at the end of V-blank N latches the
 * register and destination bank; at V-blank N+1 the enable bit self-clears
 * before the game's handler runs; the publish at the end of V-blank N+1
 * executes the latched capture with that frame's picture. While a latch is
 * pending, the next picture is never skipped.
 *
 * The one exception is a repeating capture: motion blur arms the same
 * capture every frame and blends it with its own last result. Dropping one
 * leaves the trail one picture older, and the next one replaces it. The game
 * has to say so, because a fade that builds up over a set number of captures
 * looks the same in the register. The first one always runs: the screen shows
 * the captured bank, and nothing else has filled it yet.
 */
typedef struct kj_capture_latch {
    bool pending;
    uint32_t pending_reg;
    uint32_t pending_dst_lcdc_offset;
    uint32_t pending_dst_size;
    bool repeats; /* the game re-arms this capture every frame */
    bool seeded;  /* one has run since `repeats` was set */
} kj_capture_latch;

void kj_capture_latch_init(kj_capture_latch *latch);
/* At the start of V-blank (line 192), before the game's V-blank handler:
 * clear the enable bit if the capture it belongs to has finished. */
void kj_capture_vblank_clear(kj_capture_latch *latch, uint32_t *dispcapcnt);
/* At a publish: put the capture latched at the previous publish into `run`
 * (active = 0 when there was none), then latch an enable bit set now for
 * the next frame's capture. Returns run->active. `dst_lcdc_offset` and
 * `dst_size` describe the destination bank at arming time. */
bool kj_capture_latch_publish(kj_capture_latch *latch, uint32_t dispcapcnt,
                              uint32_t dst_lcdc_offset, uint32_t dst_size, kj_frame_capture *run);
bool kj_capture_latch_armed(const kj_capture_latch *latch);
void kj_capture_latch_set_repeats(kj_capture_latch *latch, bool repeats);
/* Whether the next picture has to be drawn for the pending capture. */
bool kj_capture_latch_needs_picture(const kj_capture_latch *latch);

/* Whether the picture the next publish would show may be skipped. The rule
 * is renderer.c's: skip when two or more refreshes behind, never two in a
 * row, never while a scripted run needs the picture, and fast-forward skips
 * alternate pictures; a picture a capture needs is never skipped. */
bool kj_capture_skip_picture(bool capture_armed, uint32_t pacing_behind, bool skipped_last,
                             bool script_active, uint32_t speed);

/*
 * Publish cadence for a port whose `thirty_hz_pictures` is on. The DS side
 * keeps calling publish at every game boundary; this only observes the DS
 * V-blank count of each publish. Only two consecutive one-VBlank publish
 * intervals establish a 60 Hz publish cadence, after which the alternate
 * dry slot is eligible. A 2+ V-blank gap (field scenes, stall resync) or a
 * fallback publish resets the run, so neither ever gains a cadence skip.
 */
typedef struct kj_picture_cadence {
    uint32_t last_vblank;
    uint32_t one_vblank_run;
    bool have_last;
} kj_picture_cadence;

/* Zero a cadence; the caller owns the object's lifetime. */
void kj_picture_cadence_init(kj_picture_cadence *cadence);
/* Observe one publish and return whether the following picture may use the
 * alternate dry slot. False while `enabled` is false or on a reset. */
bool kj_picture_cadence_observe(kj_picture_cadence *cadence, bool enabled, uint32_t vblank_count,
                                bool fallback);

/* The renderer's single skip decision including the optional cadence slot.
 * Cadence is normal presentation pacing, so a scripted run still exercises
 * it; the behind skip keeps its script guard and fast-forward keeps its
 * semantics. A captured picture and a second consecutive skip are refused. */
bool kj_capture_skip_picture_cadence(bool capture_armed, uint32_t pacing_behind, bool skipped_last,
                                     bool script_active, uint32_t speed, bool cadence_due);

/* A captured bank range descriptor (what one capture result covers). */
typedef struct kj_capture_desc {
    uint8_t bank;       /* 0..3 = VRAM A..D */
    uint32_t write_ofs; /* bytes within the bank */
    uint32_t length;    /* bytes written (w * h * 2) */
    int width;
    int height;
} kj_capture_desc;

/* Does a consumer of consumer_width x consumer_height reading direct-colour
 * data at (bank, base_ofs) see the capture result? The base must be the
 * write offset, the format direct colour (TEXIMAGE format 7, or a
 * direct-colour bitmap), the row width must equal the capture width, and a
 * capture narrower than 256 must cover the consumer's height (only a
 * 256-wide capture has padding rows in the 256-byte-stride layout). */
bool kj_capture_range_matches(const kj_capture_desc *desc, uint8_t bank, uint32_t base_ofs,
                              bool direct_fmt, int consumer_width, int consumer_height);
/* A later CPU write to the bank invalidates the capture texture. */
bool kj_capture_stale(uint32_t capture_stamp, uint32_t latest_write_stamp);

/* DS BG mode -> whether slot `bg` is an extended (bitmap-capable) BG. */
bool kj_capture_bg_is_extended(int bgmode, int bg);

/* A bitmap background decoded from BGxCNT. `supported` is false when the
 * bitmap size or placement exceeds this engine's BG VRAM (or the size is
 * reserved); callers count it and draw nothing. */
typedef struct kj_bitmap_bg_info {
    bool bitmap; /* extended BG with the bitmap bit set */
    bool supported;
    bool direct; /* 16-bit direct colour (bit 15 opaque), else 8-bit indexed */
    bool wrap;   /* area overflow wraps source coordinates */
    int width;
    int height;
    uint32_t base_ofs; /* bytes into the engine's BG VRAM view */
    uint32_t bytes;
} kj_bitmap_bg_info;

void kj_bitmap_bg_decode(uint16_t bgcnt, int bgmode, int bg, int engine, uint32_t bg_vram_size,
                         kj_bitmap_bg_info *out);

/* DISPCNT display mode (bits 16-17): mode 2 is engine A VRAM display. */
typedef struct kj_vram_display_info {
    bool vram_display; /* engine A in mode 2 */
    bool main_memory;  /* mode 3: counted unsupported */
    uint8_t bank;      /* 0..3 from DISPCNT bits 18-19 */
} kj_vram_display_info;

void kj_vram_display_decode(uint32_t dispcnt, int engine, kj_vram_display_info *out);

/* A 1 KiB VRAM range's latest write stamp, read after `stamp` was taken.
 * An unwatched range is never stale (it cannot be proven unchanged either;
 * callers pick their fallback). */
bool kj_range_written_since(uint32_t latest_write_stamp, uint32_t stamp);

/* Translate an engine A BG-window byte offset to a physical bank and offset
 * within it, using the VRAMCNT bank table. False when the offset is not in
 * one bank's BG mapping (callers then use the flat BG view). */
bool kj_capture_bg_bank(uint32_t bg_off, uint32_t length, const kj_vram_bank banks[9],
                        uint8_t *bank, uint32_t *bank_ofs);

#endif
