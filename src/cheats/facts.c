/*
 * facts.c: the party, the bag and Pokemon families, asked from the game through
 * the NitroPort_Game functions each port defines.
 */

#include "cheats/facts.h"

#include "cheats/scripts.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <string.h>

#define SPECIES_MAX 493
#define ITEM_MAX 536

static void check_in_game(lua_State *L) {
    if (kj_scripts_loading()) {
        luaL_error(L, "this only works inside a handler, once the game runs");
    }
}

static void set_number(lua_State *L, const char *name, lua_Integer value) {
    lua_pushinteger(L, value);
    lua_setfield(L, -2, name);
}

static void push_mon(lua_State *L, int slot) {
    NitroPortCheatMon mon = {0};
    if (slot < 0 || slot >= NitroPort_GamePartyCount() || !NitroPort_GamePartyMon(slot, &mon)) {
        lua_pushnil(L);
        return;
    }
    lua_createtable(L, 0, 9);
    set_number(L, "id", (lua_Integer)mon.personality);
    set_number(L, "species", mon.species);
    set_number(L, "level", mon.level);
    set_number(L, "hp", mon.hp);
    set_number(L, "max_hp", mon.max_hp);
    set_number(L, "item", mon.item);
    set_number(L, "nature", (lua_Integer)(mon.personality % 25));
    lua_pushboolean(L, mon.shiny);
    lua_setfield(L, -2, "shiny");
    lua_pushboolean(L, mon.egg);
    lua_setfield(L, -2, "egg");
}

static int party_to_box(lua_State *L) {
    check_in_game(L);
    const lua_Integer slot = luaL_checkinteger(L, 1);
    const int count = NitroPort_GamePartyCount();
    luaL_argcheck(L, slot >= 1 && slot <= count, 1, "there is no Pokemon in that place");
    lua_pushboolean(L, NitroPort_GameBoxMon((int)slot - 1));
    return 1;
}

/* party[2] is the second Pokemon, or nil. */
static int party_index(lua_State *L) {
    if (lua_type(L, 2) == LUA_TNUMBER) {
        check_in_game(L);
        const lua_Integer slot = luaL_checkinteger(L, 2);
        push_mon(L, slot >= 1 && slot <= 6 ? (int)slot - 1 : -1);
        return 1;
    }
    if (strcmp(luaL_checkstring(L, 2), "to_box") != 0) {
        return luaL_error(L, "party has nothing called %s", lua_tostring(L, 2));
    }
    lua_pushcfunction(L, party_to_box);
    return 1;
}

static int party_length(lua_State *L) {
    check_in_game(L);
    lua_pushinteger(L, NitroPort_GamePartyCount());
    return 1;
}

static int bag_count(lua_State *L) {
    check_in_game(L);
    const lua_Integer item = luaL_checkinteger(L, 1);
    luaL_argcheck(L, item >= 1 && item <= ITEM_MAX, 1, "there is no such item");
    lua_pushinteger(L, NitroPort_GameItemCount((int)item));
    return 1;
}

static int bag_has_ball(lua_State *L) {
    check_in_game(L);
    lua_pushboolean(L, NitroPort_GameHasBall());
    return 1;
}

static int badges(lua_State *L) {
    check_in_game(L);
    lua_pushinteger(L, NitroPort_GameBadges());
    return 1;
}

static int first_stage(lua_State *L) {
    check_in_game(L);
    const lua_Integer species = luaL_checkinteger(L, 1);
    luaL_argcheck(L, species >= 1 && species <= SPECIES_MAX, 1, "there is no such species");
    lua_pushinteger(L, NitroPort_GameFirstStage((int)species));
    return 1;
}

static int read_only(lua_State *L) {
    return luaL_error(L, "this table can't be changed");
}

/* Gives the empty table on top a metatable that no script can change. */
static void set_behaviour(lua_State *L, const luaL_Reg *functions) {
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    lua_pushcfunction(L, read_only);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
}

void kj_facts_add(lua_State *L) {
    static const luaL_Reg party[] = {{"__index", party_index}, {"__len", party_length}, {0}};
    static const luaL_Reg bag[] = {{"count", bag_count}, {"has_ball", bag_has_ball}, {0}};
    static const luaL_Reg nothing[] = {{0}};

    lua_newtable(L);
    set_behaviour(L, party);
    lua_setfield(L, -2, "party");

    lua_newtable(L);
    set_behaviour(L, nothing);
    lua_getmetatable(L, -1);
    lua_newtable(L);
    luaL_setfuncs(L, bag, 0);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
    lua_setfield(L, -2, "bag");

    lua_pushcfunction(L, badges);
    lua_setfield(L, -2, "badges");

    lua_pushcfunction(L, first_stage);
    lua_setfield(L, -2, "first_stage");
}
