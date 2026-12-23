/*
 * facts.c: the party, the bag and Pokemon families, asked from the game through
 * the NitroPort_Game functions each port defines.
 */

#include "cheats/facts.h"

#include "cheats/scripts.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "compat/nitro/include/nitro_port_menu.h"

#include <string.h>

#define SPECIES_MAX 493
#define ITEM_MAX 536
#define ITEM_COUNT_MAX 999
#define MONEY_MAX 999999
#define REPEL_STEPS_MAX 250
#define AREA_MAX 1000
#define NAME_LETTERS 32

static int s_wanted_item;
static bool s_save_wanted;

static void check_in_game(lua_State *L) {
    if (kj_scripts_loading()) {
        luaL_error(L, "this only works inside a handler, once the game runs");
    }
}

/* For what would trip over a menu or a battle that has the bag or party open. */
static void check_in_field(lua_State *L) {
    check_in_game(L);
    if (!kj_scripts_in_field()) {
        luaL_error(L, "this only works in step, map_enter, battle_end, blackout, repel_end "
                      "and hotkey");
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
    unsigned short letters[NAME_LETTERS];
    char name[NAME_LETTERS];
    NitroPort_GameMonName(slot, letters, NAME_LETTERS);
    NitroPort_DecodeText(letters, name, sizeof(name));
    lua_createtable(L, 0, 10);
    lua_pushstring(L, name);
    lua_setfield(L, -2, "name");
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

static int party_heal(lua_State *L) {
    check_in_field(L);
    NitroPort_GameHealParty();
    return 0;
}

/* party[2] is the second Pokemon, or nil. */
static int party_index(lua_State *L) {
    if (lua_type(L, 2) == LUA_TNUMBER) {
        check_in_game(L);
        const lua_Integer slot = luaL_checkinteger(L, 2);
        push_mon(L, slot >= 1 && slot <= 6 ? (int)slot - 1 : -1);
        return 1;
    }
    const char *name = luaL_checkstring(L, 2);
    if (strcmp(name, "to_box") == 0) {
        lua_pushcfunction(L, party_to_box);
    } else if (strcmp(name, "heal") == 0) {
        lua_pushcfunction(L, party_heal);
    } else {
        return luaL_error(L, "party has nothing called %s", name);
    }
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

static int bag_add(lua_State *L) {
    check_in_field(L);
    const lua_Integer item = luaL_checkinteger(L, 1);
    const lua_Integer count = luaL_optinteger(L, 2, 1);
    luaL_argcheck(L, item >= 1 && item <= ITEM_MAX, 1, "there is no such item");
    luaL_argcheck(L, count >= 1 && count <= ITEM_COUNT_MAX, 2, "must be from 1 to 999");
    lua_pushboolean(L, NitroPort_GameAddItem((int)item, (int)count));
    return 1;
}

/* As if the player had registered it. Waits until they stand still. */
static int bag_use(lua_State *L) {
    check_in_field(L);
    const lua_Integer item = luaL_checkinteger(L, 1);
    luaL_argcheck(L, item >= 1 && item <= ITEM_MAX, 1, "there is no such item");
    const bool has = NitroPort_GameItemCount((int)item) > 0;
    if (has) {
        s_wanted_item = (int)item;
    }
    lua_pushboolean(L, has);
    return 1;
}

int NitroPort_TakeItemRequest(void) {
    const int item = s_wanted_item;
    s_wanted_item = 0;
    return item;
}

static int save_game(lua_State *L) {
    check_in_field(L);
    s_save_wanted = true;
    return 0;
}

int NitroPort_TakeSaveRequest(void) {
    const bool wanted = s_save_wanted;
    s_save_wanted = false;
    return wanted;
}

static int area_name(lua_State *L) {
    check_in_game(L);
    const lua_Integer area = luaL_checkinteger(L, 1);
    luaL_argcheck(L, area >= 0 && area <= AREA_MAX, 1, "there is no such area");
    unsigned short letters[NAME_LETTERS];
    char name[NAME_LETTERS];
    NitroPort_GameAreaName((int)area, letters, NAME_LETTERS);
    NitroPort_DecodeText(letters, name, sizeof(name));
    lua_pushstring(L, name);
    return 1;
}

static int bag_money(lua_State *L) {
    check_in_game(L);
    lua_pushinteger(L, NitroPort_GameMoney());
    return 1;
}

static int bag_add_money(lua_State *L) {
    check_in_field(L);
    const lua_Integer amount = luaL_checkinteger(L, 1);
    luaL_argcheck(L, amount >= 0 && amount <= MONEY_MAX, 1, "must be from 0 to 999999");
    NitroPort_GameAddMoney((int)amount);
    return 0;
}

static void check_steps_name(lua_State *L) {
    if (strcmp(luaL_checkstring(L, 2), "steps") != 0) {
        luaL_error(L, "repel has nothing called %s", lua_tostring(L, 2));
    }
}

static int repel_index(lua_State *L) {
    check_steps_name(L);
    check_in_game(L);
    lua_pushinteger(L, NitroPort_GameRepelSteps());
    return 1;
}

static int repel_newindex(lua_State *L) {
    check_steps_name(L);
    check_in_field(L);
    const lua_Integer steps = luaL_checkinteger(L, 3);
    luaL_argcheck(L, steps >= 0 && steps <= REPEL_STEPS_MAX, 3, "must be from 0 to 250");
    NitroPort_GameSetRepelSteps((int)steps);
    return 0;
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

/* Gives the empty table on top a metatable that no script can change. Writing
 * to the table fails unless `functions` has a __newindex. */
static void set_behaviour(lua_State *L, const luaL_Reg *functions) {
    lua_newtable(L);
    lua_pushcfunction(L, read_only);
    lua_setfield(L, -2, "__newindex");
    luaL_setfuncs(L, functions, 0);
    lua_setmetatable(L, -2);
}

void kj_facts_add(lua_State *L) {
    static const luaL_Reg party[] = {{"__index", party_index}, {"__len", party_length}, {0}};
    static const luaL_Reg bag[] = {{"count", bag_count},
                                   {"has_ball", bag_has_ball},
                                   {"add", bag_add},
                                   {"money", bag_money},
                                   {"add_money", bag_add_money},
                                   {"use", bag_use},
                                   {0}};
    static const luaL_Reg repel[] = {{"__index", repel_index}, {"__newindex", repel_newindex}, {0}};
    static const luaL_Reg nothing[] = {{0}};

    lua_newtable(L);
    set_behaviour(L, party);
    lua_setfield(L, -2, "party");

    lua_newtable(L);
    set_behaviour(L, repel);
    lua_setfield(L, -2, "repel");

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

    lua_pushcfunction(L, save_game);
    lua_setfield(L, -2, "save_game");
    lua_pushcfunction(L, area_name);
    lua_setfield(L, -2, "area_name");
    s_wanted_item = 0;
    s_save_wanted = false;

    lua_pushcfunction(L, first_stage);
    lua_setfield(L, -2, "first_stage");
}
