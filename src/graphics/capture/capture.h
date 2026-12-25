/*
 * capture.h: DS display capture on the PICA (GPU side).
 *
 * The DS capture unit copies a picture into a VRAM bank during the frame
 * after DISPCAPCNT is armed. Here the destination is a pair of GPU textures
 * (front/back) tied to the bank; the front texture is served to direct-
 * colour bitmap BGs, 3D textures and VRAM display reads of that bank range.
 * Nothing is read back to the CPU and no CPU pixel loop runs per frame.
 */
#ifndef KJ_GRAPHICS_CAPTURE_CAPTURE_H
#define KJ_GRAPHICS_CAPTURE_CAPTURE_H

#include "runtime/kj_capture_rules.h"
#include "runtime/kj_bridge.h"

#include <citro3d.h>
#include <stdbool.h>
#include <stdint.h>

bool kj_capture_init(void);
void kj_capture_exit(void);

/* Start of a published frame: remember the input the texture lookups run
 * against (valid until the next begin). Cheap when no capture has ever been
 * armed. */
void kj_capture_begin_frame(const kj_frame_input *in);

/* Execute the display capture latched for this publish, after the screens
 * have been drawn and before the frame is submitted. Does nothing when
 * `in->capture.active` is 0. */
void kj_capture_run(const kj_frame_input *in);

/* Front capture texture covering direct-colour data at `base_ofs` within
 * `bank` (0..3 = VRAM A..D), or NULL when there is no fresh capture for that
 * range. The consumer's own row width must equal the capture width (the
 * captured bytes are packed at the capture width); a capture narrower than
 * 256 also requires the consumer not to read past the captured height,
 * because only a 256-wide capture's untouched rows have a 256-byte-stride
 * layout matching a 256x256 texture. A CPU write to the bank after the
 * capture drops the result (the bitmap/3D fallbacks then read the bank's
 * CPU view). */
C3D_Tex *kj_capture_texture(uint8_t bank, uint32_t base_ofs, bool direct_fmt, int consumer_width,
                            int consumer_height);

/* Report bytes of a bank that a capture may cover (for tests/logging). */
bool kj_capture_current_desc(const kj_frame_input *in, uint8_t bank, kj_capture_desc *out);

#endif
