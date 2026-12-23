/*
 * keep.c: a tagged format. Whole numbers take one byte for every seven bits, as
 * most of what scripts keep is small.
 */

#include "cheats/keep.h"

#include <stdbool.h>
#include <string.h>

#define MAX_DEPTH 6
#define MAX_TEXT 255

enum { TAG_END, TAG_FALSE, TAG_TRUE, TAG_WHOLE, TAG_FRACTION, TAG_TEXT, TAG_TABLE };

typedef struct {
    lua_State *L;
    uint8_t *out;
    size_t size;
    size_t used;
} writer;

typedef struct {
    lua_State *L;
    const uint8_t *data;
    size_t left;
} reader;

static void put(writer *w, const void *data, size_t length) {
    if (length > w->size - w->used) {
        luaL_error(w->L, "save holds too much");
    }
    memcpy(w->out + w->used, data, length);
    w->used += length;
}

static void put_byte(writer *w, uint8_t byte) {
    put(w, &byte, 1);
}

static void put_whole(writer *w, lua_Integer value) {
    /* The sign goes last, so that small negative numbers stay short too. */
    uint64_t bits = ((uint64_t)value << 1) ^ (value < 0 ? UINT64_MAX : 0);
    while (bits >= 0x80) {
        put_byte(w, (uint8_t)(bits | 0x80));
        bits >>= 7;
    }
    put_byte(w, (uint8_t)bits);
}

static void put_table(writer *w, int index, int depth);

static void put_value(writer *w, int index, int depth) {
    lua_State *L = w->L;
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
        put_byte(w, lua_toboolean(L, index) ? TAG_TRUE : TAG_FALSE);
        break;
    case LUA_TNUMBER:
        if (lua_isinteger(L, index)) {
            put_byte(w, TAG_WHOLE);
            put_whole(w, lua_tointeger(L, index));
        } else {
            const double number = (double)lua_tonumber(L, index);
            put_byte(w, TAG_FRACTION);
            put(w, &number, sizeof(number));
        }
        break;
    case LUA_TSTRING: {
        size_t length = 0;
        const char *text = lua_tolstring(L, index, &length);
        if (length > MAX_TEXT) {
            luaL_error(L, "save can't hold text over %d letters", MAX_TEXT);
        }
        put_byte(w, TAG_TEXT);
        put_byte(w, (uint8_t)length);
        put(w, text, length);
        break;
    }
    case LUA_TTABLE:
        put_byte(w, TAG_TABLE);
        put_table(w, index, depth + 1);
        break;
    default:
        luaL_error(L, "save can't hold a %s", luaL_typename(L, index));
    }
}

static void put_table(writer *w, int index, int depth) {
    if (depth > MAX_DEPTH) {
        luaL_error(w->L, "save has too many tables inside each other");
    }
    luaL_checkstack(w->L, 4, "save");
    lua_pushnil(w->L);
    while (lua_next(w->L, index) != 0) {
        const int value = lua_gettop(w->L);
        const int key = lua_type(w->L, value - 1);
        if (key != LUA_TNUMBER && key != LUA_TSTRING) {
            luaL_error(w->L, "save can only use numbers and text as names");
        }
        put_value(w, value - 1, depth);
        put_value(w, value, depth);
        lua_settop(w->L, value - 1);
    }
    put_byte(w, TAG_END);
}

size_t kj_keep_write(lua_State *L, int index, uint8_t *out, size_t size) {
    writer w = {.L = L, .out = out, .size = size};
    put_table(&w, lua_absindex(L, index), 1);
    return w.used;
}

static const uint8_t *take(reader *r, size_t length) {
    if (length > r->left) {
        luaL_error(r->L, "kept data is damaged");
    }
    const uint8_t *data = r->data;
    r->data += length;
    r->left -= length;
    return data;
}

static lua_Integer take_whole(reader *r) {
    uint64_t bits = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        const uint8_t byte = *take(r, 1);
        bits |= (uint64_t)(byte & 0x7F) << shift;
        if (byte < 0x80) {
            break;
        }
    }
    return (lua_Integer)((bits >> 1) ^ (0 - (bits & 1)));
}

static void take_table(reader *r, int depth);

/* Pushes a value. False, with nothing pushed, at the end of a table. */
static bool take_value(reader *r, int depth) {
    const uint8_t tag = *take(r, 1);
    switch (tag) {
    case TAG_END:
        return false;
    case TAG_FALSE:
    case TAG_TRUE:
        lua_pushboolean(r->L, tag == TAG_TRUE);
        break;
    case TAG_WHOLE:
        lua_pushinteger(r->L, take_whole(r));
        break;
    case TAG_FRACTION: {
        double number;
        memcpy(&number, take(r, sizeof(number)), sizeof(number));
        lua_pushnumber(r->L, (lua_Number)number);
        break;
    }
    case TAG_TEXT: {
        const size_t length = *take(r, 1);
        lua_pushlstring(r->L, (const char *)take(r, length), length);
        break;
    }
    case TAG_TABLE:
        take_table(r, depth + 1);
        break;
    default:
        luaL_error(r->L, "kept data is damaged");
    }
    return true;
}

static void take_table(reader *r, int depth) {
    if (depth > MAX_DEPTH) {
        luaL_error(r->L, "kept data is damaged");
    }
    luaL_checkstack(r->L, 4, "save");
    lua_newtable(r->L);
    while (take_value(r, depth)) {
        const int key = lua_type(r->L, -1);
        /* Not-a-number can't be a name either, and is the only one unequal to itself. */
        const bool usable =
            key == LUA_TSTRING || (key == LUA_TNUMBER && lua_rawequal(r->L, -1, -1));
        if (!usable || !take_value(r, depth)) {
            luaL_error(r->L, "kept data is damaged");
        }
        lua_rawset(r->L, -3);
    }
}

void kj_keep_read(lua_State *L, const uint8_t *data, size_t length) {
    reader r = {.L = L, .data = data, .left = length};
    take_table(&r, 1);
}
