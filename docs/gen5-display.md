# Gen 5 display features on the PICA

This is the design and implementation of the DS display features Black and
White use that HeartGold/SoulSilver and Platinum never needed: bitmap
backgrounds, display capture (`DISPCAPCNT`) and VRAM display mode
(`DISPCNT` mode 2). The PICA does all of the work. Nothing is rasterised on
the CPU and no GPU picture is read back to the CPU.

Hardware claims are cited to GBATEK's *DS Video BG Modes / Control*, *DS
Memory Control - VRAM* and *DS Video Capture and Main Memory Display Mode*
chapters, to the coffeepot CTR pages listed at the end, and to the measured
Black 2/White 2 port facts in
the notes on the Black 2/White 2 port's renderer (items 3-5, 16-21, 27, 33 and
the verdict).

## 1. What the two games asked for

The sibling game's use of these features is the acceptance target:

- Wild encounter transition: a V-blank handler arms a 3D-only capture into
  bank D, waits two V-blanks, remaps bank D as a texture and draws the
  captured picture on a model (`ov076/enceff_model_scene.c`,
  `arm9/screentex.c`). `DISPCAPCNT = 0x81330010`.
- Field door fade: a 2D+3D+OBJ capture into bank D (`0x80330010`), then
  bank D is mapped to BG VRAM and drawn as a mode-5 direct-colour bitmap on
  BG2 over the new room (`ov021/event_fieldmap_control.c`).
- Title motion blur: every V-blank arms a capture into bank D with capture
  mode 2, source A composed and source B VRAM, EVA/EVB 12/4 or 8/8
  (`ov088/startmenu.c`), while display mode is VRAM display (bank D).
- `SCREENTEX_CaptureDisplay` optionally CPU-copies the captured bank to a
  second bank when `captureIndex != copyIndex`. The Black/White caller uses
  `SCREENTEX_CaptureDisplay(3, 3)`, so the copy does not run; see section 8.

`DISPCAPCNT` field decoding follows GBATEK: EVA bits 0-4, EVB bits 8-12,
destination bank bits 16-17, write offset bits 18-19, size bits 20-21,
source A bit 24 (0 graphics screen BG+3D+OBJ, 1 3D screen), source B bit 25
(0 VRAM bank, 1 main-memory FIFO), read offset bits 26-27, capture source
bits 29-30 (0 A, 1 B, 2/3 A+B blended), enable bit 31. Offsets are
0/0x8000/0x10000/0x18000 bytes: GBATEK's table and the Black 2/White 2
implementation agree once its halfword index is converted (its `u16`
offset 0x4000 is 32 KiB). The `bw2-render` item 17 note calls them 16 KiB
half-banks; that is a unit slip, and GBATEK is followed.

## 2. Bitmap backgrounds

Decoded from `BGxCNT` in the extended slots (mode 3 BG3, mode 4 BG3, mode 5
BG2/BG3) when bit 7 (bitmap) is set:

- bit 2 selects 16-bit direct colour (bit 15 opaque) or 8-bit indexed
  (index 0 transparent);
- bits 14-15 select 128x128, 256x256, 512x256, 512x512;
- bits 8-12 are the base in 16 KiB units (GBATEK: screen base * 16 KiB,
  ignoring `DISPCNT` 27-29 in bitmap modes);
- bit 13 wraps source coordinates, otherwise samples outside the bitmap
  are transparent. GBATEK says area overflow is ignored in bitmap modes
  3-5, while the Black 2/White 2 compositor treats bit 13 as
  wrap in bitmap modes; the game's behaviour wins and bit 13
  is honoured.

`PA..PD` and the 28-bit signed reference point (`BG2X/Y`, `BG3X/Y`) map a
screen pixel to bitmap texel coordinates exactly as for affine tile BGs.
`kj_g2d_bitmap_bg` emits a screen-aligned grid of cells with affine vertex
texcoords in 1/16-texel units; one cell covers the screen for the common
identity/near-1 scale case, and a cell is split only when an int16 texcoord
cannot hold it. The bitmap is drawn as one texture layer, so priority,
windows, BLDCNT alpha, BLDY and master brightness work through the same
`draw_layer`/`draw_span` path as every other BG. Wide layouts keep the DS's
256 columns as affine BGs do today; wide-art bands and edge stretch are for
text BGs only.

Textures are linear-memory `GPU_RGBA5551` PICA textures (the PICA format is
A1B5G5R5; DS direct-colour words are converted once at upload,
`direct_word()`). Sizes are powers of two, so `tex_w == src_w` and
`tex_h == src_h`. A non-wrapping bitmap binds `GPU_CLAMP_TO_BORDER` (border
colour 0, alpha 0) so outside pixels are transparent; a wrapping bitmap
binds `GPU_REPEAT`.

Freshness follows the kohjoh/pndse rule: **a cache hit never reads the data
it is validating.** The cache is keyed on source view, size, format and
(for indexed) palette pointer. Each entry records the `kj_vram_watch`
stamp read before its last upload. Every lookup reads only the stamp:

- If the range's latest stamp is not after the entry stamp and no palette
  change is seen, the texture is reused. The only read is a rotating spot
  check of 16 pixels (direct) or up to 16 index bytes (indexed) per frame.
  A mismatch is logged (at most 8 such lines) and forces a full resync.
- If the range stamp moved, the cache checks each 8-line tile strip's
  watch stamp separately and re-reads/re-expands **only the touched rows of
  tiles** from VRAM (or from the indexed shadow), then updates the stamp.
- Unwatched ranges (a misconfigured view) fall back to a full read rather
  than claiming unchanged.

For 8-bit indexed bitmaps the entry keeps a CPU shadow of the index bytes
(malloc, never read by the GPU) and a `kj_palette` (the atlas's palette
comparison). A palette-only change never re-reads VRAM: the changed-index
mask from `kj_palette_check` drives a recolour of only the texture pixels
whose index changed (index 0 stays transparent). This mirrors what
`kj_atlas_recolor` does for tiles, at bitmap granularity. A palette pointer
change is a cache miss and a full rebuild. Standard BG palette or the
extended BG palette slot for that BG (when `DISPCNT` bit 30 is set) is
used.

`tests/native/` covers the register decoding and address/size rules in
`capture_rules_test.c`; the upload path itself is GPU code and was compiled
for ARM, not run on hardware here.

## 3. Display capture

### Timing and latch

Per GBATEK ("capture starts at next line 0", "cleared in
line 192, regardless of capture size"):

1. The game writes `DISPCAPCNT` with enable set, during active frame N or
   V-blank N.
2. The DS-side `kj_frame.c` publish at the end of V-blank N calls
   `kj_capture_latch_publish`: it consumes the capture latched at the
   previous publish into `kj_frame_input.capture` (for this frame's
   picture) and latches the register now visible plus the destination
   bank's LCDC offset/size. The destination bank is the bank encoded in
   `DISPCAPCNT` bits 16-17; it does not depend on the current `VRAMCNT`, so
   a bank remapped back to texture before the publish still receives the
   capture.
3. At the next V-blank (`NitroPort_OnFrame`, line 192), before the game's
   V-blank handler runs, `kj_capture_vblank_clear` clears the enable bit in
   the I/O shadow when a capture is pending. The game can then re-arm; the
   publish at the end of that V-blank runs the old capture with that
   frame's picture and latches any new arming for the following frame.

The plain state machine lives in `kj_capture_rules.c`
(`kj_capture_latch_publish`, `kj_capture_vblank_clear`) and is host-tested,
including the case where the game re-arms during the capture frame.

`kj_ctr_capture_next_frame` takes `capture_armed` and calls
`kj_capture_skip_picture` (`kj_capture_rules.c`): the existing skip rule (two
refreshes behind, never twice in a row, off while a script is active,
fast-forward above 2x) is unchanged, except that an armed capture is never
skipped. The `KJ_TEST_SKIP_CAPTURE` dry-tick override also leaves capture
frames running. `capture_rules_test.c` checks the rule directly, including
the scripted-run case, because scripted emulator runs disable skipping and
cannot exercise it.

### Optional 30 Hz pictures on 60 Hz publishes

A port can set `thirty_hz_pictures = true` in its `kj_port_desc` (false by
default, so existing ports keep their every-publish behaviour). The game still
publishes at every frame boundary, and `kj_frame.c` still latches and clears
DISPCAPCNT at every publish; the renderer only integrates the cadence into the
same single `kj_ctr_capture_next_frame` skip decision. Each publish hands the
renderer `in.vblank_count` and whether it was a V-blank fallback publish.

`kj_picture_cadence_observe` needs two consecutive one-VBlank publish
intervals before it offers the alternate dry slot. A 2+ V-blank publish
(field scenes publish once per field frame) or a fallback publish resets the
run and never gains a cadence skip. On an established 60 Hz publish cadence,
the clean every-other slot builds dry (`capture = false`), the publish after
it is skipped, and the next picture is captured; `s_skipped_last` still
refuses two skipped publishes in a row. An armed capture (including a pending
one-shot or the first repeating capture) is never skipped. Scripts still
exercise the cadence (it is normal presentation, not the behind skip); the
behind rule keeps its script guard and fast-forward keeps its rules.

Transitions have two limits. Field to 60 Hz is safe: the field publishes reset
the run, so the first 60 Hz scene is captured and shown. A 60 Hz to field
transition that arrives on a dry slot already scheduled by the previous 60 Hz
publish skips that first field scene (the previous picture is held one field
frame); when it arrives after a skipped 60 Hz publish the first field scene is
kept. A blocking capture that publishes twice at consecutive V-blanks can also
look like an established one-VBlank cadence; the game-side capture arm still
protects its own picture, but the following scene may use the dry slot.
Geometry swap lifetime is unchanged: a dry scene is discarded at
`swap_buffers` and leaves the previous display frame intact until the next
captured scene swaps (checked by `g3_capture_test`; the cadence test covers
the publish boundary that drives it).

### Source A, source B, modes

- Source A (bit 24 = 0) is the composed engine A picture: 2D layers, OBJ,
  the 3D layer at BG0, windows, BLDCNT alpha and BLDY, before master
  brightness. It is rendered into an unrotated `GPU_RB_RGBA5551` capture
  surface with a second vertex shader (`shaders/g2d_cap.v.pica`) and an
  unrotated 3D fixup. Alpha writes are locked after an opaque clear so
  every composed capture pixel has bit 15 set, matching the 2D repack
  (`composite | 0x8000`) in the Black 2/White 2 port.
- Source A (bit 24 = 1) is the 3D layer alone: cleared to `CLEAR_COLOR`
  (bits 0-14 RGB, bit 15 fog not used, alpha opaque when the 5-bit alpha
  field bits 16-20 is non-zero), then the 3D scene is drawn with alpha
  coverage (bit 15 = "3D drew here", as in the sibling port's capture).
- Source B (bit 25 = 0) reads the bank named by `DISPCNT` bits 18-19 at the
  read offset (ignored and zero in VRAM display mode, per GBATEK). When a
  fresh capture of that bank and width exists it is the source texture;
  otherwise a 16-bit direct texture is uploaded from the bank's LCDC bytes
  at the read offset. Bit 15 of source B is its alpha. Source B main
  memory FIFO (bit 25 = 1) is counted unsupported and not executed.
- Capture source 0 = A only, 1 = B only, 2/3 = A+B. Mode 0 renders A
  straight into the destination back texture. Mode 1 blits B with texture
  modulate (replace). Modes 2/3 render A to the scratch texture, clear the
  capture region transparent, add A weighted by EVA, then add B weighted
  by EVB. The weighted passes use a TEV constant colour
  `round(weight * 255 / 16)` and additive blending with `SRC_ALPHA` on RGB
  and `ONE` on alpha, which implements
  `(A*EVA*A.a + B*EVB*B.a)/16` clamped to 5 bits and
  `A.a | B.a` on the alpha bit (GBATEK's formula; EVA/EVB > 16 clamp to
  16). PICA's 8-bit TEV constants mean a fractional weight can differ from
  the DS's integer `>>4` by one 5-bit step; EVA/EVB 16 and 0 are exact.

Capture sizes are 128x128, 256x64, 256x128 and 256x192 (GBATEK), written
at the 32 KiB write offset within the destination bank, wrapping at the
128 KiB bank end. Capture results always use a 256x256
`GPU_RB_RGBA5551` VRAM texture pair for the bank; the captured pixels live
at the top-left `width x height` texels, which is exactly where a
256x256 DS direct-colour texture expects them (the viewport is placed so
that sampler `v = 1 - y/256`). Pixels outside the capture size are
initialised from the bank's LCDC bytes, so a 256x256 texture read of a
256x192 capture sees the bank's untouched tail.

### Serving the result without readback

Each captured bank A-D has a front/back pair of VRAM textures. The front
is the latest completed capture; the back is the only texture the capture
renders into. At the end of a capture the front index swaps and the result
is stamped with `kj_vram_watch_now()`.

`kj_capture_texture(bank, base_ofs, direct_fmt, consumer_width,
consumer_height)` returns the front texture when:

- `direct_fmt` is true (3D `TEXIMAGE_PARAM` format 7, or a direct-colour
  bitmap; indexed bitmaps never use it),
- the bank matches, `base_ofs == write_ofs`, and the consumer's row width
  equals the capture width (a capture narrower than 256 also requires the
  consumer not to read past the capture height, since only a 256-wide
  capture's untouched rows match the 256-wide initialised padding),
- the capture is fresh: the watch stamp of the whole destination bank has
  not moved after the capture stamp.

Consumers:

- **3D textures** (`g3d/textures.c`): for format 7, the texture address is
  mapped through the `VRAMCNT` bank table for texture slots A-D; if the
  base is the capture write offset and the data does not leave the bank,
  the capture texture is returned directly. No pass is added.
- **Bitmap BGs** (`g2d_bitmap.c`): a direct-colour bitmap's BG-window base
  is resolved to a physical bank through `VRAMCNT`; a matching fresh
  capture texture is drawn instead of uploading VRAM bytes. Indexed
  bitmaps always use the upload path.
- **VRAM display** (`DISPCNT` mode 2, engine A only): shows the bank from
  `DISPCNT` bits 18-19 at offset 0. A fresh capture at offset 0 is used;
  otherwise a 256x192 direct upload from the bank's LCDC bytes is used.
  The raw direct colour bitmap ignores bit 15 (all pixels shown), bypasses
  BGs, OBJ, 3D, windows, blending and BLDY, and still gets master
  brightness (GBATEK). Engine B has no VRAM display; main-memory display
  (mode 3) stays counted unsupported, as before.

### After a CPU write to the captured bank

A capture never writes the CPU-visible VRAM arrays (that would need a
readback). `kj_vram_watch` watches the LCDC view, and a flat BG view from
its first bitmap background on (`kj_vram_watch_add` in
`src/graphics/g2d/g2d_bitmap.c`); any SDK copy, clear, DMA or
decompression reports there. If the CPU writes the captured bank after the
capture stamp, the next lookup sees the later stamp and drops the capture
result: the slot is invalidated, logged (at most 8 such lines in all,
`[capture] bank written after capture; stale result dropped bank X (stamp)`)
and counted in `capture_stale`. Consumers then fall back to the CPU view of the
bank (the 3D texture cache's normal comparison path, the bitmap upload
cache, or the VRAM-display upload). The CPU byte array holds whatever the
CPU last wrote; bytes only the GPU capture wrote are not present there.

An unreported raw-pointer write cannot be found by a spot check of the
capture result because the result lives in VRAM (the CPU cannot read it).
The watch is the contract for bank writes.

## 4. Memory budget

Existing VRAM (from `targets.c` and `offscreen.c` arithmetic; coffeepot
`gpu-rendering.md`, "Render-target memory budget", and
`rendering-2d.md`, "VRAM or linear memory"):

| Item | Bytes | KiB |
| --- | ---: | ---: |
| Top target 240x400 RGBA8 + D24S8 | 768,000 | 750 |
| Bottom target 240x320 RGBA8 + D24S8 | 614,400 | 600 |
| Optional 2x world 128x256 colour + depth | 262,144 | 256 |
| **Existing total without 2x / with 2x** | **1,382,400 / 1,644,544** | **1,350 / 1,606** |

Added only when a feature is first used (all VRAM is `vramAlloc` /
`C3D_TexInitVRAM`, never malloc):

| Item | Bytes | KiB |
| --- | ---: | ---: |
| Shared capture depth/stencil 256x256 D24S8 | 262,144 | 256 |
| Source A scratch 256x256 RGBA5551 (modes 2/3) | 131,072 | 128 |
| Capture texture pair per captured bank (2 x 256x256 RGBA5551) | 262,144 | 256 |
| Four banks captured (worst case, all A-D) | 1,048,576 | 1,024 |
| **Capture worst case total** | **1,441,792** | **1,408** |

With the 2x world surface, worst-case renderer VRAM is about 3,014 KiB of
the 6 MiB (6,291,456 bytes) VRAM (coffeepot `hardware/memory.md`). A game
that never arms capture allocates none of the capture VRAM.

Linear memory (textures are linear `C3D_TexInit` allocations, as in
`textures.c`):

- Bitmap/direct texture cache: up to 2 MiB (`BMP_BYTES_MAX`), 8 entries.
  One 512x512 RGBA5551 texture is 512 KiB; 256x256 is 128 KiB; 128x128 or
  256x64 is 32 KiB. GPU-read memory is `linearAlloc` through `C3D_TexInit`;
  eviction is pinned against textures used in the same frame.
- Indexed bitmap shadows: malloc, CPU-only, one byte per source pixel
  (at most 256 KiB for 512x512); never handed to the GPU.
- Per-frame quad arena: the existing 16,384-quad frame arena. A bitmap BG
  normally uses one quad; an extreme affine transform can split to at most
  32x32 cells (1024 quads) before counting unsupported.
- Capture source A reuses the existing 2D retained-layer quads and 3D
  vertex/index buffers.

## 5. GPU passes and buffers

### Buffers each pass writes

| Buffer | Owner | Written by | Read by |
| --- | --- | --- | --- |
| Top/bottom screen RGBA8 targets | `targets.c` | `screen_draw` only | display transfer |
| LCD backbuffers | libctru/GSP | display transfer at FrameEnd | display |
| Capture texture front (per bank) | `capture.c` | one-time init blit; never a capture | bitmap, 3D, VRAM display, source B (old picture) |
| Capture texture back (per bank) | `capture.c` | the capture pass for that bank | nothing until it swaps to front |
| Source A scratch | `capture.c` | source A render in modes 2/3 | weighted TEV passes |
| Shared capture depth/stencil | `capture.c` | depth clear + source A render | source A render depth/stencil tests |
| Bitmap/direct textures (linear) | `g2d_bitmap.c` | CPU upload/recolour (stamp-gated) | bitmap BG, source B, init blit, VRAM display |
| Frame arena quads | `gpu.c` | per-frame |

The screen is drawn before the capture runs, and the capture writes only a
bank's **back** texture while every reader (screen VRAM display, bitmap BG,
3D textures, source B) reads the **front**, so a capture pass can never
write over the picture still on screen. Ping-pong also guarantees nothing
samples a texture in the pass that renders into it (coffeepot
`gpu-rendering.md`, "Render to texture"). The capture result only becomes
visible at the next publish, matching the DS's frame-after timing. Screen
targets are still only written between `C3D_FrameBegin` (which waits for
the previous GPU frame) and `renderer_wait_shown`/`C3D_FrameEnd`, unchanged.

### Extra work per captured frame

| Situation | Passes |
| --- | --- |
| Mode 0, source A composed or 3D-only | 1 source A render into the destination back |
| Mode 0/1, source B | 1 full-rect textured quad |
| Modes 2/3 | 1 source A render to scratch + 1 clear quad + 1-2 weighted quads |
| First capture of a bank (or geometry/CPU-write re-init) | 2 init blits (one per texture), not per frame |
| VRAM display screen | replaces the normal screen draw with 1 textured quad (+ master brightness pass if active) |
| Bitmap BG | 1 quad normally; 0 extra GPU commands when its texture is unchanged and the screen is otherwise retained/skipped |
| 3D sampling a capture texture | 0 extra passes |
| Stale result | 0 extra passes; fallback upload only if the CPU bytes changed |

A picture that a capture needs is never skipped, so its source A and capture
passes are always submitted. A repeating capture, which the game declares with
`NitroPort_CaptureRepeats`, only needs its first picture.

### Unchanged frames

With none of these features in use a frame issues the same GPU commands as
before. The added per-frame work is register tests:

- `renderer_prepare_frame` calls `kj_bitmap_begin_frame` (increment a
  counter) and `kj_capture_begin_frame` (store a pointer, increment a
  counter).
- `kj_capture_run` starts with `if (in->capture.active == 0) return;`, one
  byte test because the DS-side latch leaves `active` zero.
- `kj_screen_draw` reaches the mode-2 test only after the existing
  forced-blank/mode-0/mode-1 handling; that is the same `display_mode`
  register already read, and engine A mode 2 only adds a field decode.
- `kj_g2d_prepare_span` still reads `BGxCNT` once; the bitmap branch runs
  only for the extended slots with bit 7 set, a case that previously
  counted unsupported. Text, affine and OBJ layers take the same path.
- `kj_tex_get` adds one check for `d.fmt == 7` (a direct-colour texture)
  before the existing cache lookup; non-direct formats do nothing.
- `kj_g2d_exit`/`kj_capture_exit` free nothing when nothing was allocated.

## 6. Counted, never substituted silently

These cases still count through `unsupported_modes` (or log a capture
reason once):

- VRAM display on engine B and main-memory display mode 3 (`DISPCNT`
  mode 3), as the engine already counted.
- Display capture with source B = main-memory FIFO (bit 25) in modes that
  use B; source B read ranges that wrap past the 128 KiB bank; capture
  allocation failure; source B unavailable for mode 1.
- Capture results whose geometry is larger than one bank or whose base is
  not the capture write offset are not served from the capture texture; a
  fresh capture whose range does not match a direct-colour consumer is
  counted and logged (the CPU fallback cannot contain the captured bytes).
- Bitmaps whose size or base exceeds the engine's BG VRAM (engine B large
  bitmaps, out-of-range screen base), and mode 6's large bitmap.
- Bitmap OBJ mode 3 and other unsupported 2D modes remain counted exactly
  as before.

The only "fallback" is the explicit CPU-view upload after a capture goes
stale or when a consumer's range does not match the capture; it is logged
and counted, not a silent substitute.

## 7. What is not verified here

- These GPU paths (TEV blend rounding, viewport/sampler orientation,
  VRAM-display output, bitmap affine sampling, init blits) are reasoned
  from the sources below and compiled for ARM; they have not been
  pixel-compared against an oracle here.
- Capture texture sampling through `TEXIMAGE_PARAM` with a DS texture
  smaller than 256 in either dimension normalises through the capture's
  256x256 backing, so a repeat wrap period is 256 texels rather than the
  smaller DS width. The game's 256x256 capture resource is exact.
- Source B main-memory FIFO and CPU reads/copies of a captured bank are
  not modelled (section 8).
- Mode 2/3 TEV weighting is 8-bit; exact DS 5-bit `>>4` results can differ
  by one step for fractional weights.
- The first capture of a bank, and a re-init after a CPU write or geometry
  change, reads the bank's full 128 KiB CPU view once to seed the
  untouched rows; that is a setup cost, not a per-frame read.

## 8. Readback boundary

Serving the capture result as a GPU texture to 3D textures, bitmap BGs
and VRAM display, with the enable bit cleared when the DS would, needs no
readback and is implemented. The case that would need one is a **CPU read
or CPU-to-CPU copy of the captured bank's bytes**: the capture result only
exists in GPU textures, and the emulated VRAM byte array is not written by
the GPU. The known site is `SCREENTEX_CaptureDisplay` in
`arm9/screentex.c`: after the capture it runs
`MIi_CpuCopyFast(captureBank, copyBank, 0x18000)` when
`captureIndex != copyIndex`. Black/White's only call site is
`SCREENTEX_CaptureDisplay(3, 3)`, so that copy does not run; if a future
call copies to another bank, it would read stale CPU bytes unless the copy
is implemented as a GPU texture copy at the call site. Likewise any
direct CPU read of a captured bank is stale. This is reported rather than
papered over; no readback was added.

## Sources consulted

- GBATEK (<https://problemkaputt.de/gbatek.htm>):
  *DS Video BG Modes / Control* (`DISPCNT` display modes 0-3, BG modes,
  `BGxCNT` bitmap sizes and bases); *DS Video Capture and Main Memory
  Display Mode* (`DISPCAPCNT`, offsets, enable self-clear, blend formula);
  *DS Memory Control - VRAM* (VRAMCNT MST/OFS mappings for BG banks and
  texture slots); *DS 3D I/O Map* `CLEAR_COLOR`.
- Coffeepot CTR, `hardware/gpu.md` (command lists, tiled render targets,
  transfer engine), `hardware/gpu-internal-registers.md` (framebuffer
  `FRAMEBUFFER_DIM`, `COLORBUFFER_FORMAT` RGBA5551, texture formats and
  wrap modes, `BLEND_COLOR`, TEV constant colour), `hardware/memory.md`
  (6 MiB VRAM, linear/VRAM pools), `hardware/display.md` and
  `hardware/gpu-external-registers.md` (display transfer and TextureCopy),
  `engineering/PICA200/gpu-rendering.md` (render-to-texture API, never
  sample the texture being rendered into, VRAM budget, draw-call cost),
  `engineering/PICA200/rendering-2d.md` (tiled layout and Morton order,
  power-of-two sizes, linear vs VRAM textures, swizzle, render-target
  orientation caveats), `engineering/memory-and-cache.md` (pool choice and
  cache/flush rules).
- the notes on the Black 2/White 2 port's renderer items 3-5, 16-21, 27, 33 and
  the verdict (bitmap formats/sizes, capture timing/latch, source A/B and
  writer modes, known title/transition uses).
- Black 2/White 2 port source read for mechanics only:
  `n3ds/nitro/ds2d_compose.c` (`compose_bitmap_bg`, capture latch and
  `capture_main`), `n3ds/nitro/g3_raster.c` (`G3RasterCapture`).
- Aletheia BW sources for actual call sites: `arm9/screentex.c`,
  `ov075/enceff_screen_tex.c`, `ov076/enceff_model_scene.c`,
  `ov021/event_fieldmap_control.c`, `ov021/fld3d_ci.c`, `ov088/startmenu.c`,
  `ov203/demo3d_data.c`.
- Sinjoh `docs/ARCHITECTURE.md` and `docs/LESSONS.md` (bridge boundary,
  frame flow, capture producers/skip policy, linear vs malloc pitfall).

## 9. Host tests

`tests/native/capture_rules_test.c` (added to `run_host.py`) checks:
register decoding (field positions, sizes, offset steps, EVA/EVB clamp,
enable), latch timing (arming publish does not execute; next V-blank clears
enable; next publish runs the old capture and latches a re-arm for the
frame after), range matching, staleness (`>` not `>=`, unwatched not
stale), the skip policy (armed capture never skipped, including while a
script is active), bitmap BG decoding (sizes, direct/indexed, wrap, base,
engine A/B limits), VRAM display decoding and BG-window-to-bank resolution.
`tests/native/picture_cadence_test.c` covers the opt-in 30 Hz cadence,
field and fallback transitions, pending and repeating captures, scripted
cadence, lag/fast-forward, the never-two skips rule and the default-off port
option.

Mutation checks (temporary edits, then reverted):

- Staleness rule changed from `latest > capture_stamp` to
  `latest >= capture_stamp`: `capture_rules_test` fails on "equal stamp is
  fresh".
- Latch order changed so the current arming is latched before the pending
  capture is taken: `capture_rules_test` fails on "armed capture does not
  run in its arming frame".
