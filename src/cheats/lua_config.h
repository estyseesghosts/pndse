/*
 * lua_config.h: Lua's headers, set up for this program.
 *
 * Include this and never lua.h itself. LUA_32BITS changes the size of Lua's
 * numbers, so every file that talks to Lua has to agree on it.
 */

#ifndef KJ_CHEATS_LUA_CONFIG_H
#define KJ_CHEATS_LUA_CONFIG_H

/* The Old 3DS has no integer divide and is slow at doubles. */
#define LUA_32BITS 1

#include "third_party/lua/lua.h"

#include "third_party/lua/lauxlib.h"
#include "third_party/lua/lualib.h"

#endif
