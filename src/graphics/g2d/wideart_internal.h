/*
 * wideart_internal.h: private interface between wideart.c and host tests.
 * Never include this outside the G2D implementation / wide-art test fixture.
 */
#ifndef KJ_GRAPHICS_G2D_WIDEART_INTERNAL_H
#define KJ_GRAPHICS_G2D_WIDEART_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Validate and load one package-time blob. The blob is borrowed and need not
 * outlive the call. On failure the module is left exactly as after
 * kj_wideart_exit(); a later valid call may succeed. No GPU ownership is
 * transferred out of wideart.c. */
bool kj_wideart_load(const uint8_t *blob, size_t blob_size);

#endif
