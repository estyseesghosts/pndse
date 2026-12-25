#ifndef KJ_GRAPHICS_G2D_G2D_H
#define KJ_GRAPHICS_G2D_G2D_H

#include "runtime/kj_bridge.h"
#include "graphics/pica/gpu.h"
#include "graphics/pica/targets.h"

#include <stdbool.h>
#include <stdint.h>

bool kj_g2d_init(void);
void kj_g2d_exit(void);

/* Draw one DS engine's display onto a screen target: backdrop, BG and OBJ
 * layers in DS priority order with the 3D layer at BG0's slot (engine A),
 * colour effects and master brightness. */
void kj_screen_draw(int screen, int engine, const kj_frame_input *in);

/* Where a view draw goes on a target: DS pixel (x, y) maps to
 * (x * sx + ox, y * sy + oy), clipped to the physical rectangle
 * [clip_x0, clip_x1) x [clip_y0, clip_y1). */
typedef struct kj_g2d_view {
    float sx, sy;
    float ox, oy;
    int clip_x0, clip_y0, clip_x1, clip_y1;
} kj_g2d_view;

/* Draw one DS engine's display through `view` without clearing the target:
 * pixels outside the clip rectangle are left as they are. A view draw has
 * no wide layout or side bands. The 3D layer is not mapped
 * through the view: it draws as on the whole target. `view` is borrowed for
 * the call; NULL or a clip rectangle off the target draws nothing. */
void kj_screen_draw_view(int screen, int engine, const kj_frame_input *in, const kj_g2d_view *view);

/* Solid rectangles in the target's physical pixels (no DS scaling), drawn
 * in one pass. `rects` is borrowed for the call. */
typedef struct kj_g2d_rect {
    int x0, y0, x1, y1;
    uint32_t rgba; /* r | g << 8 | b << 16 | a << 24 */
} kj_g2d_rect;
void kj_g2d_fill_rects(int screen, const kj_g2d_rect *rects, int count);

/* Atlas tiles stretched over physical-pixel rectangles (nearest), in one
 * pass. `slot` is from kj_atlas_tile() this frame; `rgba` modulates the
 * tile. `rects` is borrowed for the call. */
typedef struct kj_g2d_tile_rect {
    int x0, y0, x1, y1;
    uint16_t slot;
    uint32_t rgba; /* r | g << 8 | b << 16 | a << 24 */
} kj_g2d_tile_rect;
void kj_g2d_tiles(int screen, const kj_g2d_tile_rect *rects, int count);

/* Fill the 256x192 backbuffer of capture target `target` from composed
 * engine A (2D + 3D + OBJ, before master brightness) or from the 3D layer
 * alone. `target` is an unrotated capture surface configured by capture.c;
 * depth is cleared here and colour is cleared to the composed backdrop (or
 * the 3D clear colour for 3D-only). */
void kj_g2d_capture_source(const kj_frame_input *in, const kj_target *target, bool source_3d_only);

/* Fill the top screen's 32-column side bands by stretching each text BG's
 * edge tiles, and run windows that reach a DS screen edge across those
 * bands. Off by default. Has no effect while a wide layout is active. */
void kj_g2d_set_edge_stretch(bool enabled);

typedef struct kj_g2d_stats {
    uint32_t bg_quads, obj_quads, draws, spans;
    uint32_t unsupported_modes; /* modes drawn as nothing; must be zero in the corpus */
    uint32_t capture_frames;    /* display captures executed */
    uint32_t capture_stale;     /* capture results dropped after a CPU bank write */
    uint32_t bitmap_uploads;    /* bitmap VRAM reads / palette recolours */
    uint32_t wide_windows;      /* window side rectangles over the wide columns */
    uint32_t layout_segments;   /* wide-layout segments drawn (issue #16) */
    uint32_t dropped_quads;
    uint32_t skipped_screens, reused_layers, rebuilt_layers;
    uint32_t char_bytes_compared; /* retained layers' character-range checks */
    /* Wide-art key work, measured only in profile builds. Calls are per
     * engine/bg; the byte totals are logical inputs hashed. */
    uint32_t wide_key_calls[2][4];
    uint32_t wide_key_map_bytes, wide_key_char_bytes, wide_key_pal_bytes;
    uint64_t wide_key_ticks;
} kj_g2d_stats;

/* Shared counters for modules outside g2d (capture runs, bitmap uploads). */
void kj_g2d_note_unsupported(void);
void kj_g2d_note_capture_frame(void);
void kj_g2d_note_capture_stale(void);
void kj_g2d_note_bitmap_upload(void);

/* Start of a frame (after kj_atlas_begin_frame): pins retained layers. */
void kj_g2d_begin_frame(void);

void kj_g2d_take_stats(kj_g2d_stats *out);

#endif
