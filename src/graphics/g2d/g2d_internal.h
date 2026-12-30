/*
 * g2d_internal.h: private interface shared by the g2d implementation files.
 * Never include this outside src/graphics/g2d.
 */
#ifndef KJ_GRAPHICS_G2D_G2D_INTERNAL_H
#define KJ_GRAPHICS_G2D_G2D_INTERNAL_H

#include "runtime/kj_capture_rules.h"
#include "graphics/g2d/g2d.h"
#include "graphics/layout/layout.h"
#include "runtime/kj_side_rules.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The context of one engine's span. */
typedef struct kj_g2d_span {
    const kj_frame_input *in;
    const kj_target *target;
    int screen;
    int engine;
    const uint8_t *regs;
    uint32_t dispcnt;
    const uint8_t *bg_vram;
    uint32_t bg_vram_size;
    const uint8_t *obj_vram;
    uint32_t obj_vram_size;
    int y0, y1; /* span lines [y0, y1) */
    /* The wide layout (top screen only; nrows 0 = draw as the DS). */
    const kj_layout_row *rows;
    uint32_t nrows;
    bool battle_obj_anchors;
    bool field_player; /* OBJ pass uses fifths of a DS pixel for mixed scales */
    /* NULL: the whole target. */
    const kj_g2d_view *view;
    /* Edge-stretched side bands (top screen, no view, no wide layout). */
    bool edge_stretch;
    /* Offscreen capture surface: unrotated projection, no wide layout or
     * side bands, no master brightness (display capture runs before it). */
    bool capture;
} kj_g2d_span;

/* A kj_g2d_run of quads: either in the frame arena (reserve a worst case, give the
 * tail back) or in a retained layer's own buffer (ext = true). Retained runs
 * also record each quad's atlas slot and the range of character bytes read,
 * which is what their reuse check compares next frame. */
typedef struct kj_g2d_run {
    kj_v2d *v;
    uint32_t first;
    uint32_t count;
    uint32_t cap;
    bool ext;
    uint16_t *slots;
    uint32_t char_lo, char_hi;
    bool incomplete; /* a tile found no atlas slot: rebuild, do not retain */
} kj_g2d_run;

static inline uint16_t r16(const uint8_t *regs, unsigned off) {
    return (uint16_t)(regs[off] | (regs[off + 1] << 8));
}

static inline uint32_t r32(const uint8_t *regs, unsigned off) {
    return (uint32_t)regs[off] | ((uint32_t)regs[off + 1] << 8) | ((uint32_t)regs[off + 2] << 16) |
           ((uint32_t)regs[off + 3] << 24);
}

/* Retained-layer policy: a layer is reusable only when every byte it
 * consumed is byte-identical. g2d_retained.c owns the caches and their
 * persistent allocations; the orchestrator decides when to build. */
/* kj_g2d_affine_extent_for rejects any span needing more than 8192 quads,
 * and a 64x64-tile text map is 4096 plus its side columns, so 8192 is the
 * whole range of retainable layers: whatever passes the map-snapshot fit
 * check always fits the quad buffer. HW-C Dec 27: with 2304 the battle
 * backdrop (a zoomed affine layer whose extent is 2305..8192 quads)
 * overflowed on every drawn picture, the overflow cleared the cache, and
 * each picture rebuilt the whole layer (~10 ms on Old 3DS). */
#define KJ_G2D_CACHE_QUADS 8192u
#define KJ_G2D_MAP_MAX 8192u
/* Text and OBJ compare the first 16 key bytes; affine uses all 64 (matrix,
 * scroll, span lines, view signature, atlas generation). */
#define KJ_G2D_CACHE_KEY_BYTES 64u
/* One 32x8 quad per 8-line row on each side of a 192-line screen. */
#define KJ_G2D_EDGE_QUADS 48u

/* A text layer's wide-art key before its colours go in: the hash of its map
 * and of every tile the map names, whose bytes lie in [char_lo, char_hi). */
typedef struct kj_g2d_art {
    bool known;
    uint32_t banks; /* palette banks the map names */
    uint32_t char_lo, char_hi;
    uint64_t hash;
} kj_g2d_art;

typedef struct kj_g2d_layer_cache {
    /* Compared with VRAM and palette RAM every picture: kj_bytes_same is
     * only fast on word-aligned ranges, so these come before `valid`. */
    _Alignas(uint32_t) uint8_t key[KJ_G2D_CACHE_KEY_BYTES];
    uint16_t pal[256]; /* the layer's palette (BG or OBJ) as built */
    uint8_t map[KJ_G2D_MAP_MAX];
    bool valid;
    uint32_t map_off, map_len;
    uint8_t *chars;
    uint32_t char_lo, char_len, char_cap;
    uint8_t ext[0x2000];
    const uint8_t *ext_src;
    kj_v2d *quads;
    uint16_t slots[KJ_G2D_CACHE_QUADS];
    uint32_t count;
    /* OBJ: per (priority, semi) sub-ranges of quads */
    uint32_t sub_first[9], sub_count[9];
    uint8_t oam[0x400];
    int8_t oam_wide_dx[128];
    /* text BG on the top screen: its wide-art bands (at most 2 quads) */
    kj_v2d *band;
    uint32_t band_count;
    kj_g2d_art art; /* of the map and tiles as built */
    /* text BG with edge stretch: its side-band quads */
    kj_v2d *edge;
    uint32_t edge_count;
    /* text BG with a side rule: how many of `quads`, at its end, are the
     * side columns' (g2d_sides.c) */
    uint32_t side_count;
} kj_g2d_layer_cache;

_Static_assert(offsetof(kj_g2d_layer_cache, pal) % 4 == 0 &&
                   offsetof(kj_g2d_layer_cache, map) % 4 == 0 &&
                   offsetof(kj_g2d_layer_cache, ext) % 4 == 0 &&
                   offsetof(kj_g2d_layer_cache, oam) % 4 == 0,
               "retained copies must be word-aligned for kj_bytes_same");

typedef struct kj_g2d_screen_memo {
    bool drawn;
    int engine;
    uint32_t layout_generation;
    uint8_t regs[KJ_LINE_REG_BYTES];
    uint16_t pal[512];
} kj_g2d_screen_memo;

extern kj_g2d_layer_cache kj_g2d_bg_cache[2][4];
extern kj_g2d_layer_cache kj_g2d_obj_cache[2];
extern kj_g2d_screen_memo kj_g2d_memo[2];
extern uint32_t kj_g2d_skipped_screens, kj_g2d_reused_layers, kj_g2d_rebuilt_layers;
extern uint32_t kj_g2d_char_bytes_compared;
/* Bumped when the atlas state g2d can observe changes in a way that cannot be
 * proved identical (an atlas-full build); part of the affine retention key. */
extern uint32_t kj_g2d_atlas_generation;

enum kj_g2d_affine_rebuild_reason {
    KJ_G2D_AFFINE_REBUILD_TRANSFORM,
    KJ_G2D_AFFINE_REBUILD_MAP,
    KJ_G2D_AFFINE_REBUILD_TILES,
    KJ_G2D_AFFINE_REBUILD_PALETTE,
    KJ_G2D_AFFINE_REBUILD_ATLAS,
    KJ_G2D_AFFINE_REBUILD_REASON_COUNT
};

#ifndef HGSS_PROFILE_OFF
extern uint32_t kj_g2d_affine_reused, kj_g2d_affine_rebuilt, kj_g2d_affine_shifted;
extern uint32_t kj_g2d_affine_reason[KJ_G2D_AFFINE_REBUILD_REASON_COUNT];
#endif

bool kj_g2d_cache_alloc(kj_g2d_layer_cache *lc);
/* Lazily acquire the wide-art band quad storage. The retained module owns
 * both its allocation and its release, like the quad array. */
bool kj_g2d_band_alloc(kj_g2d_layer_cache *lc);
/* The same for the KJ_G2D_EDGE_QUADS edge-band quads. */
bool kj_g2d_edge_alloc(kj_g2d_layer_cache *lc);
void kj_g2d_layer_cache_reset(kj_g2d_layer_cache *lc);
bool kj_g2d_chars_same(const kj_g2d_layer_cache *lc, const uint8_t *vram);
void kj_g2d_chars_keep(kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t lo, uint32_t hi);
/* BG map snapshots are logical byte ranges that may wrap at the end of BG
 * VRAM; both bytes and lengths are in bytes. The retained module owns the
 * snapshot buffer and the exact comparison; the compositor decides reuse. */
bool kj_g2d_map_matches(const kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t vram_size,
                        uint32_t offset, uint32_t length);
void kj_g2d_map_keep(kj_g2d_layer_cache *lc, const uint8_t *vram, uint32_t vram_size,
                     uint32_t offset, uint32_t length);

/* Borrowed source state for one cache decision. The compositor fills this
 * from the DS span; the retained module decides validity and owns the copies.
 * All buffers are borrowed for the call only. */
typedef struct kj_g2d_bg_cache_source {
    const uint8_t *key;  /* up to KJ_G2D_CACHE_KEY_BYTES bytes */
    const uint16_t *pal; /* 512 bytes */
    const uint8_t *vram; /* BG VRAM, including the wrapped map address space */
    uint32_t vram_size;
    uint32_t map_off, map_len;
    const uint8_t *ext; /* NULL or 0x2000 bytes of extended palette */
} kj_g2d_bg_cache_source;

typedef struct kj_g2d_obj_cache_source {
    const uint8_t *key;    /* 16 bytes */
    const uint8_t *oam;    /* 0x400 bytes */
    const int8_t *wide_dx; /* NULL or 128 bytes at wide_dx_off */
    uint32_t wide_dx_off;
    const uint16_t *pal; /* 512 bytes */
    const uint8_t *ext;  /* NULL or 0x2000 bytes */
    const uint8_t *vram; /* OBJ character VRAM */
} kj_g2d_obj_cache_source;

/* Per-range VRAM watch stamps (P8). INERT BY DEFAULT: no pndse caller
 * enables them, so adopted wrappers below behave exactly like the exact
 * comparisons until a port opts in after closing unwatched VRAM writers
 * (notably FLD3D_CI_DarkenCapturedScreen). A range outside a watched region
 * is KJ_G2D_WATCH_UNWATCHED and is always compared byte-for-byte. */
#define KJ_G2D_WATCH_UNWATCHED UINT32_MAX
extern uint32_t kj_g2d_watch_skipped_bytes;
void kj_g2d_watch_init(const void *memory, size_t size_bytes);
void kj_g2d_watch_add(const void *memory, size_t size_bytes);
void kj_g2d_watch_enable(bool enabled);
uint32_t kj_g2d_watch_now(void);
void kj_g2d_watch_written(const void *dest, uint32_t size_bytes);
uint32_t kj_g2d_watch_latest(const void *range, uint32_t size_bytes);
/* Adoption wrappers: exact comparisons plus stamp skips when enabled and
 * every consumed VRAM range is watched and clean. */
bool kj_g2d_bg_cache_matches_watched(const kj_g2d_layer_cache *lc,
                                     const kj_g2d_bg_cache_source *src, size_t key_bytes);
bool kj_g2d_obj_cache_matches_watched(const kj_g2d_layer_cache *lc,
                                      const kj_g2d_obj_cache_source *src);

/* matches: true only when every saved source byte is unchanged; never mutates
 * the cache. keep: copies the sources into the entry and publishes valid only
 * if the map and character snapshots both succeeded; on failure valid is
 * false and the caller must rebuild. The compositor supplies char_lo/hi. */
bool kj_g2d_bg_cache_matches(const kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src,
                             size_t key_bytes);
/* tiles_match: the map, the character bytes read and the place of the
 * extended palette are unchanged; registers and colours may not be.
 * keep_colors: take the sources' colours into an entry whose tiles match. */
bool kj_g2d_bg_tiles_match(const kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src);
void kj_g2d_bg_keep_colors(kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src);
void kj_g2d_bg_cache_keep(kj_g2d_layer_cache *lc, const kj_g2d_bg_cache_source *src,
                          uint32_t char_lo, uint32_t char_hi, size_t key_bytes);
bool kj_g2d_obj_cache_matches(const kj_g2d_layer_cache *lc, const kj_g2d_obj_cache_source *src);
void kj_g2d_obj_cache_keep(kj_g2d_layer_cache *lc, const kj_g2d_obj_cache_source *src,
                           uint32_t char_lo, uint32_t char_hi);

/* g2d_effects.c: DS window/blend/brightness state and passes. */
typedef struct kj_g2d_fx {
    uint16_t bldcnt;
    int mode;
    float eva, evb, evy;
    bool windows;
    bool objwin;
    uint8_t region_enable[4]; /* bits 0-5: BG0-3, OBJ, effects */
    uint8_t active;           /* bit r: region r can occur (outside always) */
} kj_g2d_fx;

extern kj_g2d_stats kj_g2d_counters;

void kj_g2d_set_xform_x(const kj_target *t, float k, float add);
void kj_g2d_set_xform(const kj_target *t);
/* The span's mapping: its view's, or the whole target's. */
void kj_g2d_set_span_xform(const kj_g2d_span *c);
/* Paint a view span's clip rectangle and set its stencil: the view's
 * equivalent of the target clear. `rgba` is r | g << 8 | b << 16 | a << 24. */
void kj_g2d_view_clear(const kj_g2d_span *c, uint32_t rgba, uint8_t stencil);
int kj_g2d_phys_x(const kj_target *t, int x);
int kj_g2d_phys_y(const kj_target *t, int y);
void kj_g2d_read_fx(const kj_g2d_span *c, kj_g2d_fx *f);
uint8_t kj_g2d_bg0_window_on(const kj_g2d_fx *f);
/* The 3D layer's rear plane (CLEAR_COLOR) at BG0 priority (g2d_effects.c). */
void kj_g2d_3d_rear_plane(const kj_g2d_span *c, const kj_g2d_fx *f, uint8_t stencil_flags);
/* The offscreen 2x world surface composited into BG0's place (g2d_effects.c). */
void kj_g2d_composite_world_2x(const kj_g2d_span *c);
void kj_g2d_stencil_write_all(uint8_t ref, uint8_t test_mask);
void kj_g2d_blend_off(void);
void kj_g2d_blend_alpha(float eva, float evb);
void kj_g2d_open_wide_3d_scissor(const kj_g2d_span *c);
void kj_g2d_write_windows(const kj_g2d_span *c);
void kj_g2d_brightness_pass(const kj_g2d_fx *f);
void kj_g2d_master_brightness(const kj_g2d_span *c, uint16_t mb);
void kj_g2d_side_black(void);

/* g2d_layers.c: palette/tile sources and decode helpers. */
const uint16_t *kj_g2d_pltt_ptr(const kj_ds_memory *mem, int engine, int kind);
const uint8_t *kj_g2d_ext_bg_slot(const kj_frame_input *in, int engine, int slot);
const uint8_t *kj_g2d_ext_obj(const kj_frame_input *in, int engine);
bool kj_g2d_run_begin(kj_g2d_run *r, uint32_t cap);
void kj_g2d_run_end(kj_g2d_run *r);

/* The tile range and map bytes an affine BG's build will visit. Shared by the
 * decoder and the retained check so they cannot disagree about coverage. */
typedef struct kj_g2d_affine_extent {
    bool shifted; /* PA = PD = 0x100, PB = PC = 0: integer-step fast path */
    bool ext;     /* 16-bit map entries with an extended palette */
    float ox, oy;
    int tx0, tx1, ty0, ty1;
    int tiles; /* size / 8 */
    uint32_t char_base, scr_base;
    uint32_t map_off, map_len; /* logical VRAM range covering visited map bytes */
    bool map_fits;             /* map_len <= KJ_G2D_MAP_MAX */
} kj_g2d_affine_extent;
bool kj_g2d_affine_extent_for(const kj_g2d_span *c, int bg, bool ext16,
                              kj_g2d_affine_extent *out);

/* g2d_layers.c: decode one BG/OAM kind into a quad kj_g2d_run. */
uint32_t kj_g2d_text_bg(const kj_g2d_span *c, int bg, kj_g2d_run *out);
uint32_t kj_g2d_affine_bg(const kj_g2d_span *c, int bg, bool ext16, kj_g2d_run *out);
uint32_t kj_g2d_objs(const kj_g2d_span *c, int prio, bool semi, kj_g2d_run *out);
/* A text BG's edge tiles stretched over the side bands, into `v` (room for
 * `cap` quads). Returns the quad count; sets *incomplete when a tile found
 * no atlas slot. */
uint32_t kj_g2d_edge_bands(const kj_g2d_span *c, int bg, kj_v2d *v, uint32_t cap, bool *incomplete);

/* The atlas tile of a text BG at map position (x, y), which wraps. Notes the
 * tile's bytes in `out`. False when there is nothing to draw: a blank tile,
 * or no atlas slot (then out->incomplete is set). */
typedef struct kj_g2d_text_ref {
    uint16_t slot;
    bool hflip, vflip;
} kj_g2d_text_ref;
bool kj_g2d_text_tile(const kj_g2d_span *c, int bg, int x, int y, kj_g2d_run *out,
                      kj_g2d_text_ref *ref);

/* g2d_sides.c: append the quads of a text BG's side columns, as its rule
 * says, to a retained run (out->slots is required). Returns their count. */
uint32_t kj_g2d_side_quads(const kj_g2d_span *c, int bg, const kj_side_rule *rule, kj_g2d_run *out);

/* Recolour the atlas tiles a retained layer's quads name. Their bytes, and
 * where their palettes live, must be as they were when the layer was built. */
void kj_g2d_recolor(const uint16_t *slots, uint32_t count);

/* One layer's prepared quads: retained buffer (base != NULL) or frame arena. */
typedef struct kj_g2d_drawable {
    const kj_v2d *base;
    uint32_t first;
    uint32_t count;
} kj_g2d_drawable;

#define KJ_G2D_ALL_LAYERS 0x1Fu

typedef struct kj_g2d_prepared {
    kj_g2d_drawable bg[4];
    kj_g2d_drawable band[4]; /* wide-art bands (retained top-screen text BGs) */
    kj_g2d_drawable edge[4]; /* edge-stretched side bands (text BGs) */
    bool bg_ok[4];
    bool bg_text[4];
    C3D_Tex *bg_tex[4]; /* bitmap BG texture; NULL for text/affine/3D */
    bool bg_wrap[4];
    kj_g2d_drawable obj[9]; /* priority * 2 + semi; [8]: OBJ-window OBJs */
    bool obj_ok;
    bool all_reused;
} kj_g2d_prepared;

/* An affine or extended-affine BG, retained when every byte it consumed is
 * unchanged. Shares the text layer's cache, snapshots and atlas pinning. */
bool kj_g2d_affine_bg_retained(const kj_g2d_span *c, int bg, bool ext16, kj_g2d_drawable *out);
/* Layers whose registers hold still on all 192 lines, including affine layers
 * with the shifted (identity) matrix and uniform scroll. */
uint32_t kj_g2d_steady_layers(const kj_line_regs *lines, int engine);
void kj_g2d_prepare_span(const kj_g2d_span *c, uint32_t layers, bool retain, kj_g2d_prepared *pr);
void kj_g2d_draw_span(kj_g2d_span *c, const kj_g2d_prepared *pr, bool draw_3d, bool *drew_3d);

/* DS VRAM display mode (DISPCNT mode 2): draw the bank's raw 256x192 bitmap. */
void kj_g2d_vram_display_draw(kj_g2d_span *c, uint8_t bank);

/* A bitmap BG's prepared draw: quads in the frame arena, the texture they
 * sample, and whether the texture was uploaded or recoloured this frame. */
typedef struct kj_g2d_bitmap_draw {
    uint32_t first, count; /* arena quads */
    C3D_Tex *tex;
    bool wrap;
    bool changed;
    bool capture; /* tex is a capture result texture */
} kj_g2d_bitmap_draw;

bool kj_g2d_bitmap_bg(const kj_g2d_span *c, int bg, const kj_bitmap_bg_info *info,
                      kj_g2d_bitmap_draw *out);

/* Reset the per-engine palette snapshots. Called from kj_g2d_init. */
void kj_g2d_layers_reset(void);

#endif
