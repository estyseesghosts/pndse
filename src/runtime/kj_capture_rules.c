/*
 * kj_capture_rules.c: see kj_capture_rules.h. Plain arithmetic and register
 * decoding, safe to compile for the host tests and for either side of the
 * bridge.
 */
#include "kj_capture_rules.h"

#include "kj_vram_watch.h"

#include <string.h>

bool kj_capture_decode(uint32_t raw, kj_capture_reg *out) {
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if ((raw & KJ_CAP_ENABLE) == 0u) {
        return false;
    }
    out->raw = raw;
    out->eva = raw & 31u;
    if (out->eva > 16u) {
        out->eva = 16u;
    }
    out->evb = (raw >> 8) & 31u;
    if (out->evb > 16u) {
        out->evb = 16u;
    }
    out->dst_bank = (raw >> 16) & 3u;
    out->write_ofs = ((raw >> 18) & 3u) * KJ_CAP_OFFSET_STEP;
    out->size_code = (raw >> 20) & 3u;
    kj_capture_dims(out->size_code, &out->width, &out->height);
    out->src_a = (raw >> 24) & 1u;
    out->src_b = (raw >> 25) & 1u;
    out->read_ofs = ((raw >> 26) & 3u) * KJ_CAP_OFFSET_STEP;
    out->mode = (raw >> 29) & 3u;
    return true;
}

void kj_capture_dims(unsigned size_code, int *width, int *height) {
    static const int WIDTH[4] = {128, 256, 256, 256};
    static const int HEIGHT[4] = {128, 64, 128, 192};
    const unsigned code = size_code & 3u;

    if (width != NULL) {
        *width = WIDTH[code];
    }
    if (height != NULL) {
        *height = HEIGHT[code];
    }
}

uint32_t kj_capture_bytes(const kj_capture_reg *reg) {
    return (uint32_t)reg->width * (uint32_t)reg->height * 2u;
}

bool kj_capture_uses_b(const kj_capture_reg *reg) {
    return reg->mode == 1u || reg->mode >= 2u;
}

void kj_capture_latch_init(kj_capture_latch *latch) {
    memset(latch, 0, sizeof(*latch));
}

void kj_capture_vblank_clear(kj_capture_latch *latch, uint32_t *dispcapcnt) {
    if (latch->pending && dispcapcnt != NULL) {
        *dispcapcnt &= ~KJ_CAP_ENABLE;
    }
}

bool kj_capture_latch_publish(kj_capture_latch *latch, uint32_t dispcapcnt,
                              uint32_t dst_lcdc_offset, uint32_t dst_size, kj_frame_capture *run) {
    kj_capture_reg reg;

    memset(run, 0, sizeof(*run));
    if (latch->pending) {
        /* The pick armed last V-blank runs with this frame's picture. A
         * latched value with the enable bit set is always decodable. */
        if (kj_capture_decode(latch->pending_reg, &reg)) {
            run->active = 1u;
            run->dst_bank = (uint8_t)reg.dst_bank;
            run->reg = latch->pending_reg;
            run->dst_lcdc_offset = latch->pending_dst_lcdc_offset;
            run->dst_size = latch->pending_dst_size;
            latch->seeded = true;
        }
    }
    latch->pending = false;
    if (kj_capture_decode(dispcapcnt, &reg)) {
        latch->pending = true;
        latch->pending_reg = dispcapcnt;
        latch->pending_dst_lcdc_offset = dst_lcdc_offset;
        latch->pending_dst_size = dst_size;
    }
    return run->active != 0u;
}

bool kj_capture_latch_armed(const kj_capture_latch *latch) {
    return latch->pending;
}

void kj_capture_latch_set_repeats(kj_capture_latch *latch, bool repeats) {
    if (latch->repeats != repeats) {
        latch->repeats = repeats;
        latch->seeded = false;
    }
}

bool kj_capture_latch_needs_picture(const kj_capture_latch *latch) {
    return latch->pending && !(latch->repeats && latch->seeded);
}

void kj_picture_cadence_init(kj_picture_cadence *cadence) {
    if (cadence == NULL) {
        return;
    }
    memset(cadence, 0, sizeof(*cadence));
}

bool kj_picture_cadence_observe(kj_picture_cadence *cadence, bool enabled, uint32_t vblank_count,
                                bool fallback) {
    if (cadence == NULL) {
        return false;
    }
    if (!enabled) {
        kj_picture_cadence_init(cadence);
        return false;
    }
    if (!cadence->have_last) {
        cadence->have_last = true;
        cadence->last_vblank = vblank_count;
        cadence->one_vblank_run = 0u;
        return false;
    }
    const uint32_t delta = vblank_count - cadence->last_vblank;
    cadence->last_vblank = vblank_count;
    if (fallback || delta != 1u) {
        cadence->one_vblank_run = 0u;
        return false;
    }
    if (cadence->one_vblank_run < 2u) {
        ++cadence->one_vblank_run;
    }
    return cadence->one_vblank_run >= 2u;
}

bool kj_capture_skip_picture(bool capture_armed, uint32_t pacing_behind, bool skipped_last,
                             bool script_active, uint32_t speed) {
    return kj_capture_skip_picture_cadence(capture_armed, pacing_behind, skipped_last,
                                           script_active, speed, false);
}

bool kj_capture_skip_picture_cadence(bool capture_armed, uint32_t pacing_behind, bool skipped_last,
                                     bool script_active, uint32_t speed, bool cadence_due) {
    if (capture_armed || skipped_last) {
        return false;
    }
    const bool behind = pacing_behind >= 2u && !script_active;
    const bool fast = speed > 2u;
    const bool cadence = cadence_due;
    return behind || fast || cadence;
}

bool kj_capture_range_matches(const kj_capture_desc *desc, uint8_t bank, uint32_t base_ofs,
                              bool direct_fmt, int consumer_width, int consumer_height) {
    if (desc == NULL || !direct_fmt || desc->length == 0u) {
        return false;
    }
    if (desc->bank != bank || desc->write_ofs != base_ofs || desc->width != consumer_width) {
        return false;
    }
    return desc->width == 256 || consumer_height <= desc->height;
}

bool kj_capture_stale(uint32_t capture_stamp, uint32_t latest_write_stamp) {
    return latest_write_stamp != KJ_VRAM_UNWATCHED && latest_write_stamp > capture_stamp;
}

bool kj_range_written_since(uint32_t latest_write_stamp, uint32_t stamp) {
    return latest_write_stamp != KJ_VRAM_UNWATCHED && latest_write_stamp > stamp;
}

bool kj_capture_bg_is_extended(int bgmode, int bg) {
    return (bgmode == 3 && bg == 3) || (bgmode == 4 && bg == 3) ||
           (bgmode == 5 && bg >= 2 && bg <= 3);
}

void kj_bitmap_bg_decode(uint16_t bgcnt, int bgmode, int bg, int engine, uint32_t bg_vram_size,
                         kj_bitmap_bg_info *out) {
    static const int WIDTH[4] = {128, 256, 512, 512};
    static const int HEIGHT[4] = {128, 256, 256, 512};
    const unsigned size = (bgcnt >> 14) & 3u;

    memset(out, 0, sizeof(*out));
    (void)engine;
    if (!kj_capture_bg_is_extended(bgmode, bg) || (bgcnt & 0x80u) == 0u) {
        return;
    }
    out->bitmap = true;
    out->direct = (bgcnt & 0x0004u) != 0u;
    out->wrap = (bgcnt & 0x2000u) != 0u;
    out->width = WIDTH[size];
    out->height = HEIGHT[size];
    out->base_ofs = ((uint32_t)(bgcnt >> 8) & 31u) * 0x4000u;
    out->bytes = (uint32_t)out->width * (uint32_t)out->height * (out->direct ? 2u : 1u);
    if (out->base_ofs > bg_vram_size || out->bytes > bg_vram_size - out->base_ofs) {
        out->supported = false;
        return;
    }
    out->supported = true;
}

void kj_vram_display_decode(uint32_t dispcnt, int engine, kj_vram_display_info *out) {
    const unsigned mode = (dispcnt >> 16) & 3u;

    memset(out, 0, sizeof(*out));
    if (engine != 0) {
        return;
    }
    if (mode == 2u) {
        out->vram_display = true;
        out->bank = (uint8_t)((dispcnt >> 18) & 3u);
    } else if (mode == 3u) {
        out->main_memory = true;
    }
}

bool kj_capture_bg_bank(uint32_t bg_off, uint32_t length, const kj_vram_bank banks[9],
                        uint8_t *bank, uint32_t *bank_ofs) {
    if (banks == NULL || bank == NULL || bank_ofs == NULL || length == 0u) {
        return false;
    }
    for (unsigned i = 0; i < 9u; ++i) {
        const kj_vram_bank *b = &banks[i];
        uint32_t base;
        uint32_t size;

        if (!b->enabled || b->mst != 1u) {
            continue;
        }
        switch (i) {
        case 0:
        case 1:
        case 2:
        case 3: /* A-D: 128 KiB slots at 128 KiB steps */
            base = b->ofs * 0x20000u;
            size = 0x20000u;
            break;
        case 4: /* E: 64 KiB at the window base */
            base = 0u;
            size = 0x10000u;
            break;
        case 5:
        case 6: /* F/G: 16 KiB at OFS.0*16K + OFS.1*64K */
            base = (uint32_t)(b->ofs & 1u) * 0x4000u + (uint32_t)(b->ofs & 2u) * 0x8000u;
            size = 0x4000u;
            break;
        default: /* H/I are engine B's BG banks, not engine A's */
            continue;
        }
        if (bg_off >= base && length <= size - (bg_off - base)) {
            *bank = (uint8_t)i;
            *bank_ofs = bg_off - base;
            return true;
        }
    }
    return false;
}
