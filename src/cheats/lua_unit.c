/*
 * lua_unit.c: compiles Lua as one unit, the way its own onelua.c does.
 *
 * The vendored files stay unmodified: their settings are made here, and their
 * internal functions become static so none can clash with the game's names.
 */

#define LUA_CORE
#define LUA_LIB

/* Levels of nesting. Each costs C stack, and the parser is the hungry part. */
#define LUAI_MAXCCALLS 100

/* Lua would mix in the clock and an address. Runs have to repeat exactly. */
#define luai_makeseed() 1u

#include "third_party/lua/lprefix.h"

#include "cheats/lua_config.h"

#undef LUAI_FUNC
#undef LUAI_DDEC
#undef LUAI_DDEF
#define LUAI_FUNC static
#define LUAI_DDEC(def)
#define LUAI_DDEF static

#pragma GCC diagnostic ignored "-Wunused-function"

#include "third_party/lua/lzio.c"
#include "third_party/lua/lctype.c"
#include "third_party/lua/lopcodes.c"
#include "third_party/lua/lmem.c"
#include "third_party/lua/lundump.h"
#include "third_party/lua/lstate.c"
#include "third_party/lua/lgc.c"
#include "third_party/lua/llex.c"
#include "third_party/lua/lcode.c"
#include "third_party/lua/lparser.c"
#include "third_party/lua/ldebug.c"
#include "third_party/lua/lfunc.c"
#include "third_party/lua/lobject.c"
#include "third_party/lua/ltm.c"
#include "third_party/lua/lstring.c"
#include "third_party/lua/ltable.c"
#include "third_party/lua/ldo.c"
#include "third_party/lua/lvm.c"
#include "third_party/lua/lapi.c"
#include "third_party/lua/lauxlib.c"
#include "third_party/lua/lbaselib.c"
#include "third_party/lua/lmathlib.c"
#include "third_party/lua/ltablib.c"

/* Compiled scripts can crash the interpreter, so they are never read. */
static LClosure *luaU_undump(lua_State *L, ZIO *Z, Table *anchor, const char *name, int fixed) {
    (void)Z;
    (void)anchor;
    (void)name;
    (void)fixed;
    luaG_runerror(L, "compiled scripts are not supported");
}

static int luaU_dump(lua_State *L, const Proto *f, lua_Writer w, void *data, int strip) {
    (void)f;
    (void)w;
    (void)data;
    (void)strip;
    luaG_runerror(L, "compiled scripts are not supported");
}
