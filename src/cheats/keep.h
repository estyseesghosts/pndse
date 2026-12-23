/*
 * keep.h: turns a script's `save` table into bytes and back.
 *
 * Tables may hold numbers, true and false, short text and more tables. Anything
 * else is an error in the script. Reading trusts nothing: the bytes come from
 * the SD card.
 */

#ifndef KJ_CHEATS_KEEP_H
#define KJ_CHEATS_KEEP_H

#include <stddef.h>
#include <stdint.h>

#include "cheats/lua_config.h"

/* Writes the table at `index` and returns its size. Raises a Lua error when it
 * holds something that can't be kept or needs more than `size` bytes. */
size_t kj_keep_write(lua_State *L, int index, uint8_t *out, size_t size);

/* Pushes the table that `data` holds. Raises a Lua error, with nothing useful
 * pushed, when the bytes are damaged. */
void kj_keep_read(lua_State *L, const uint8_t *data, size_t length);

#endif
