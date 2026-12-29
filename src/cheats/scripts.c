#include "cheats/scripts.h"

#include "app/cheats.h"
#include "app/keyvalue.h"
#include "cheats/events.h"
#include "cheats/facts.h"
#include "cheats/heap.h"
#include "cheats/keep.h"
#include "cheats/lua_config.h"
#include "cheats/names.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "diagnostics/log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEAP_BYTES (128u * 1024u)
#define MAX_HANDLERS 96
#define LOAD_STEPS 200000
#define EVENT_STEPS 20000
#define MAX_PAGES 16
#define MAX_LOG_LINES 100 /* a script may log on every event of a long session */
#define LOG_LINE_BYTES 200
#define NO_CHEAT (-1)
#define PLATINUM_LAST_ITEM 467 /* the Secret Key */
#define START_BYTES 512        /* for what a script's file puts in `save` */

typedef struct {
    char name[KJ_SCRIPT_NAME_MAX + 1];
    uint32_t switches; /* the ones it turned on, turned off again if it fails */
    int globals;       /* registry reference */
    int start;         /* and of the bytes of `save` as its file left it */
    bool stopped;
} script;

typedef struct {
    int event;
    int cheat;
    int function; /* registry reference */
} handler;

typedef struct {
    char title[KJ_PAGE_TEXT];
    int cheat;
    int function; /* registry reference */
} menu_page;

typedef struct {
    const menu_page *page;
    kj_page_row *rows;
    int max, count;
} page_call;

typedef struct {
    const kj_event *event;
    int function;
    int count;
    int32_t values[KJ_EVENT_MAX_FIELDS];
} event_call;

typedef struct {
    const char *source;
    size_t length;
    const char *settings;
    size_t settings_length;
} script_load;

static struct {
    lua_State *lua;
    void *memory;
    kj_heap heap;
    script scripts[KJ_SCRIPTS_MAX];
    int script_count;
    uint32_t touched;               /* see kj_scripts_touched_switch */
    handler handlers[MAX_HANDLERS]; /* in the order scripts were loaded */
    int handler_count;
    menu_page pages[MAX_PAGES];
    int page_count;
    uint64_t listening; /* one bit per event */
    int current;        /* the script that is running, or NO_CHEAT */
    bool in_field;      /* the event being raised lets scripts act */
    bool loading;
    uint32_t random;
    int log_lines;
    char game[16];
    uint8_t *kept; /* the last data restored, for scripts that are off today */
    size_t kept_length;
} s;

_Static_assert(NITRO_PORT_EVENT_COUNT <= 64, "s.listening has one bit per event");

static void *lua_memory(void *user, void *block, size_t old_size, size_t new_size) {
    return kj_heap_resize(user, block, old_size, new_size);
}

static void out_of_steps(lua_State *L, lua_Debug *debug) {
    (void)debug;
    luaL_error(L, "took too long");
}

/* ------------------------------------------------- what a script can call */

static int api_log(lua_State *L) {
    if (s.log_lines >= MAX_LOG_LINES) {
        return 0;
    }
    ++s.log_lines;

    char line[LOG_LINE_BYTES] = "";
    size_t used = 0;
    const int count = lua_gettop(L);
    for (int i = 1; i <= count && used < sizeof(line) - 1; ++i) {
        const char *text = luaL_tolstring(L, i, NULL);
        const int added =
            snprintf(line + used, sizeof(line) - used, "%s%s", i > 1 ? " " : "", text);
        used += added > 0 ? (size_t)added : 0;
        lua_pop(L, 1);
    }
    kj_log("[cheats] %s: %s", s.scripts[s.current].name, line);
    return 0;
}

/* A number from 1 to n. Its own generator: the game's would change every later
 * event of the run. */
static int api_roll(lua_State *L) {
    const lua_Integer sides = luaL_checkinteger(L, 1);
    luaL_argcheck(L, sides >= 1, 1, "must be at least 1");
    s.random ^= s.random << 13;
    s.random ^= s.random >> 17;
    s.random ^= s.random << 5;
    lua_pushinteger(L, (lua_Integer)(((uint64_t)s.random * (uint32_t)sides) >> 32) + 1);
    return 1;
}

static int api_has(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    lua_pushboolean(L, kj_event_find(name) >= 0 || kj_cheats_find_switch(name) >= 0);
    return 1;
}

static int api_listen(lua_State *L) {
    const int event = (int)lua_tointeger(L, lua_upvalueindex(1));
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (!s.loading) {
        return luaL_error(L, "on.%s must be outside of any handler", kj_event_get(event)->name);
    }
    if (s.handler_count == MAX_HANDLERS) {
        return luaL_error(L, "too many handlers");
    }
    lua_settop(L, 1);
    const int function = luaL_ref(L, LUA_REGISTRYINDEX);
    s.handlers[s.handler_count++] =
        (handler){.event = event, .cheat = s.current, .function = function};
    s.listening |= UINT64_C(1) << event;
    return 0;
}

static int api_page(lua_State *L) {
    const char *title = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!s.loading) {
        return luaL_error(L, "page must be outside of any handler");
    }
    if (s.page_count == MAX_PAGES) {
        return luaL_error(L, "too many pages");
    }
    menu_page *page = &s.pages[s.page_count];
    page->cheat = s.current;
    snprintf(page->title, sizeof(page->title), "%s", title);
    lua_settop(L, 2);
    page->function = luaL_ref(L, LUA_REGISTRYINDEX);
    ++s.page_count;
    return 0;
}

static int listen_to_nothing(lua_State *L) {
    (void)L;
    return 0;
}

/* on.NAME: a game without the event skips the handler, so that one missing
 * feature does not cost the whole script. */
static int on_index(lua_State *L) {
    const char *name = luaL_checkstring(L, 2);
    const int event = kj_event_find(name);
    if (event < 0) {
        kj_log("[cheats] %s: this game has no event called %.40s", s.scripts[s.current].name, name);
        lua_pushcfunction(L, listen_to_nothing);
        return 1;
    }
    lua_pushinteger(L, event);
    lua_pushcclosure(L, api_listen, 1);
    return 1;
}

static int check_switch(lua_State *L) {
    const char *name = luaL_checkstring(L, 2);
    const int index = kj_cheats_find_switch(name);
    if (index < 0) {
        return luaL_error(L, "there is no switch called %s", name);
    }
    return index;
}

static int set_index(lua_State *L) {
    const int index = check_switch(L);
    if (s.loading) {
        s.touched |= UINT32_C(1) << index;
    }
    lua_pushboolean(L, NitroPort_Cheat((NitroPortCheat)index));
    return 1;
}

static int set_newindex(lua_State *L) {
    const int index = check_switch(L);
    luaL_checktype(L, 3, LUA_TBOOLEAN);
    const bool on = lua_toboolean(L, 3);
    const uint32_t bit = UINT64_C(1) << index;
    script *owner = &s.scripts[s.current];
    owner->switches = on ? owner->switches | bit : owner->switches & ~bit;
    s.touched |= bit;
    kj_cheats_set_switch(index, on);
    return 0;
}

/* species.SHINX is 403, and species[403] is "SHINX" for messages. */
static int name_index(lua_State *L) {
    const kj_name_table *table = lua_touserdata(L, lua_upvalueindex(1));
    if (lua_type(L, 2) == LUA_TNUMBER) {
        lua_pushstring(L, kj_name_of(table, (int)luaL_checkinteger(L, 2)));
        return 1;
    }
    /* Settings are in lower case: item[option.l] with `l = bicycle`. */
    const char *name = luaL_checkstring(L, 2);
    char upper[40];
    size_t n = 0;
    for (; name[n] != '\0' && n < sizeof(upper) - 1; ++n) {
        upper[n] = (char)toupper((unsigned char)name[n]);
    }
    upper[n] = '\0';
    const int number = name[n] == '\0' ? kj_name_find(table, upper) : -1;
    if (number < 0) {
        return luaL_error(L, "there is no %s called %s", table->lua_name, name);
    }
    lua_pushinteger(L, number);
    return 1;
}

static int read_only(lua_State *L) {
    return luaL_error(L, "this table can't be changed");
}

/* ------------------------------------------------------------- the sandbox */

/* Pushes an empty table that reads through the function `index`, which gets
 * `context` as its upvalue, and writes through `newindex`. */
static void push_proxy(lua_State *L, lua_CFunction index, const void *context,
                       lua_CFunction newindex) {
    lua_newtable(L);
    lua_createtable(L, 0, 2);
    lua_pushlightuserdata(L, (void *)context);
    lua_pushcclosure(L, index, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, newindex);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
}

/* Replaces the table on top with a view of it that scripts cannot change, or
 * one script could break another. */
static void lock_table(lua_State *L) {
    lua_newtable(L);
    lua_createtable(L, 0, 2);
    lua_rotate(L, -3, -1); /* view, metatable, table */
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, read_only);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
}

/* Copies the named fields of the table on top into the one below it, then pops
 * the source. */
static void copy_fields(lua_State *L, const char *const *names) {
    for (; *names != NULL; ++names) {
        lua_getfield(L, -1, *names);
        lua_setfield(L, -3, *names);
    }
    lua_pop(L, 1);
}

/* Builds what every script sees, in the registry under "sandbox". No pcall, or
 * a script could swallow the step limit. No setmetatable, no raw access and no
 * load, which are ways out. */
static int build_sandbox(lua_State *L) {
    static const char *const base[] = {"assert", "error", "ipairs",   "next",     "pairs",
                                       "select", "type",  "tonumber", "tostring", NULL};
    static const char *const math[] = {"abs",  "ceil",       "floor", "fmod",       "huge",
                                       "max",  "maxinteger", "min",   "mininteger", "sqrt",
                                       "type", "tointeger",  NULL};
    static const char *const table[] = {"concat", "insert", "pack", "remove",
                                        "sort",   "unpack", NULL};

    lua_newtable(L);
    lua_pushcfunction(L, luaopen_base);
    lua_call(L, 0, 1);
    copy_fields(L, base);

    lua_newtable(L);
    lua_pushcfunction(L, luaopen_math);
    lua_call(L, 0, 1);
    copy_fields(L, math);
    lock_table(L);
    lua_setfield(L, -2, "math");

    lua_newtable(L);
    lua_pushcfunction(L, luaopen_table);
    lua_call(L, 0, 1);
    copy_fields(L, table);
    lock_table(L);
    lua_setfield(L, -2, "table");

    lua_pushcfunction(L, api_log);
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, api_log);
    lua_setfield(L, -2, "print");
    lua_pushcfunction(L, api_roll);
    lua_setfield(L, -2, "roll");

    lua_pushcfunction(L, api_page);
    lua_setfield(L, -2, "page");

    push_proxy(L, on_index, NULL, read_only);
    lua_setfield(L, -2, "on");
    push_proxy(L, set_index, NULL, set_newindex);
    lua_setfield(L, -2, "set");
    for (int i = 0; i < KJ_NAME_TABLES; ++i) {
        push_proxy(L, name_index, &kj_name_tables[i], read_only);
        lua_setfield(L, -2, kj_name_tables[i].lua_name);
    }

    lua_newtable(L);
    lua_pushstring(L, s.game);
    lua_setfield(L, -2, "id");
    lua_pushcfunction(L, api_has);
    lua_setfield(L, -2, "has");
    lock_table(L);
    lua_setfield(L, -2, "game");
    kj_facts_add(L);

    lua_setfield(L, LUA_REGISTRYINDEX, "sandbox");
    return 0;
}

/* Pushes the value of a setting: on and off, a whole number, or text. */
static void push_setting(lua_State *L, const char *value, size_t length) {
    if (kj_keyvalue_equals(value, length, "on") || kj_keyvalue_equals(value, length, "off")) {
        lua_pushboolean(L, kj_keyvalue_equals(value, length, "on"));
        return;
    }
    lua_pushlstring(L, value, length);
    int is_integer = 0;
    const lua_Integer number = lua_tointegerx(L, -1, &is_integer);
    if (is_integer) {
        lua_pop(L, 1);
        lua_pushinteger(L, number);
    }
}

/* Pushes the table of the running script's settings. */
static void push_options(lua_State *L, const script_load *load) {
    const char *name = s.scripts[s.current].name;
    const size_t name_length = strlen(name);
    kj_keyvalue_reader reader;
    const char *key, *value;
    size_t key_length, value_length;

    lua_newtable(L);
    kj_keyvalue_init(&reader, load->settings, load->settings_length);
    while (kj_keyvalue_next(&reader, &key, &key_length, &value, &value_length)) {
        if (key_length <= name_length + 1 || key[name_length] != '.' ||
            !kj_keyvalue_equals(key, name_length, name)) {
            continue;
        }
        lua_pushlstring(L, key + name_length + 1, key_length - name_length - 1);
        push_setting(L, value, value_length);
        lua_settable(L, -3);
    }
}

/* Pushes the running script's `save`. */
static void push_save(lua_State *L) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, s.scripts[s.current].globals);
    lua_pushstring(L, "save");
    lua_rawget(L, -2);
    lua_remove(L, -2);
    if (!lua_istable(L, -1)) {
        luaL_error(L, "save must stay a table");
    }
}

/* Runs in a protected call, with a script_load as its argument. */
static int load_script(lua_State *L) {
    const script_load *load = lua_touserdata(L, 1);
    char chunk[KJ_SCRIPT_NAME_MAX + 8];

    snprintf(chunk, sizeof(chunk), "@%s.lua", s.scripts[s.current].name);
    if (luaL_loadbufferx(L, load->source, load->length, chunk, "t") != LUA_OK) {
        return lua_error(L);
    }

    /* Its globals are its own, and reading falls through to the sandbox. */
    lua_newtable(L);
    push_options(L, load);
    lua_setfield(L, -2, "option");
    lua_newtable(L);
    lua_setfield(L, -2, "save");
    lua_pushvalue(L, -1);
    s.scripts[s.current].globals = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_createtable(L, 0, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "sandbox");
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setupvalue(L, -2, 1);

    lua_sethook(L, out_of_steps, LUA_MASKCOUNT, LOAD_STEPS);
    lua_call(L, 0, 0);

    uint8_t bytes[START_BYTES];
    push_save(L);
    const size_t length = kj_keep_write(L, -1, bytes, sizeof(bytes));
    lua_pushlstring(L, (const char *)bytes, length);
    s.scripts[s.current].start = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

/* ------------------------------------------------------------------ events */

static void push_event(lua_State *L, const event_call *call) {
    lua_createtable(L, 0, call->count);
    for (int i = 0; i < call->count; ++i) {
        const kj_event_field *field = &call->event->fields[i];
        if (field->is_bool) {
            lua_pushboolean(L, call->values[i] != 0);
        } else {
            lua_pushinteger(L, call->values[i]);
        }
        lua_setfield(L, -2, field->name);
    }
}

/* The names cover all three games, but HeartGold and SoulSilver added items. */
static int32_t last_item(void) {
    return strcmp(s.game, "platinum") == 0 ? PLATINUM_LAST_ITEM : INT32_MAX;
}

/* The value on top of the stack as the game's number for `field`. */
static int32_t check_answer(lua_State *L, const kj_event_field *field) {
    if (field->is_bool) {
        if (!lua_isboolean(L, -1)) {
            luaL_error(L, "%s must be true or false", field->name);
        }
        return lua_toboolean(L, -1);
    }
    int is_integer = 0;
    const lua_Integer value = lua_tointegerx(L, -1, &is_integer);
    if (!is_integer) {
        luaL_error(L, "%s must be a whole number", field->name);
    }
    return (int32_t)value;
}

/* Reads the event table at `index` back into `call`. A name the event does not
 * have is a typing mistake that would otherwise do nothing, so it is an error. */
static void read_answers(lua_State *L, int index, event_call *call) {
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "?";
        if (kj_event_find_field(call->event, name) == NULL) {
            luaL_error(L, "%s has no value called %s", call->event->name, name);
        }
        lua_pop(L, 1);
    }
    for (int i = 0; i < call->count; ++i) {
        const kj_event_field *field = &call->event->fields[i];
        lua_getfield(L, index, field->name);
        const int32_t answer = check_answer(L, field);
        lua_pop(L, 1);
        if (answer == call->values[i]) {
            continue;
        }
        if (!field->writable) {
            luaL_error(L, "%s can't be changed", field->name);
        }
        if (strcmp(field->name, "item") == 0 && answer > last_item() && answer <= field->max) {
            luaL_error(L, "Platinum has no item %d", (int)answer);
        }
        if (answer < field->min || answer > field->max) {
            luaL_error(L, "%s must be from %d to %d, not %d", field->name, (int)field->min,
                       (int)field->max, (int)answer);
        }
        call->values[i] = answer;
    }
}

/* Runs in a protected call, with an event_call as its argument. */
static int run_handler(lua_State *L) {
    event_call *call = lua_touserdata(L, 1);

    push_event(L, call);
    lua_rawgeti(L, LUA_REGISTRYINDEX, call->function);
    lua_pushvalue(L, 2);
    lua_sethook(L, out_of_steps, LUA_MASKCOUNT, EVENT_STEPS);
    lua_call(L, 1, 0);
    read_answers(L, 2, call);
    return 0;
}

static void refresh_listening(void) {
    s.listening = 0;
    for (int i = 0; i < s.handler_count; ++i) {
        if (!s.scripts[s.handlers[i].cheat].stopped) {
            s.listening |= UINT64_C(1) << s.handlers[i].event;
        }
    }
}

/* Turns a script off for good, with the error on top of the stack as reason. */
static void stop_script(int index) {
    script *failed = &s.scripts[index];
    /* Only text: converting anything else allocates, and nothing here would
     * catch a failure. */
    const char *reason = lua_type(s.lua, -1) == LUA_TSTRING ? lua_tostring(s.lua, -1) : NULL;

    kj_log("[cheats] %s is off: %.200s", failed->name, reason != NULL ? reason : "unknown error");
    lua_pop(s.lua, 1);
    failed->stopped = true;
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        if ((failed->switches >> i) & 1u) {
            kj_cheats_set_switch(i, false);
        }
    }
    refresh_listening();
}

/* Calls `function` with `argument` for script `index`. */
static bool protected_call(int index, lua_CFunction function, void *argument) {
    s.current = index;
    lua_pushcfunction(s.lua, function);
    lua_pushlightuserdata(s.lua, argument);
    const int status = lua_pcall(s.lua, 1, 0, 0);
    lua_sethook(s.lua, NULL, 0, 0);
    s.current = NO_CHEAT;
    return status == LUA_OK;
}

int NitroPort_CheatListens(NitroPortCheatEvent event) {
    return !NitroPort_CheatsPaused() && ((s.listening >> event) & 1u) != 0;
}

int NitroPort_CheatEvent(NitroPortCheatEvent event, int *values, int count) {
    /* A script's own actions raise events too, and must not call it back. */
    if (!NitroPort_CheatListens(event) || s.current != NO_CHEAT) {
        return 0;
    }
    const kj_event *info = kj_event_get((int)event);
    if (count != (int)kj_event_field_count(info)) {
        kj_log("[cheats] %s was raised with %d values, a mistake in the port", info->name, count);
        return 0;
    }

    int changed = 0;
    s.in_field = info->field;
    for (int i = 0; i < s.handler_count; ++i) {
        const handler *listener = &s.handlers[i];
        if (listener->event != (int)event || s.scripts[listener->cheat].stopped) {
            continue;
        }
        event_call call = {.event = info, .function = listener->function, .count = count};
        for (int v = 0; v < count; ++v) {
            call.values[v] = values[v];
        }
        if (!protected_call(listener->cheat, run_handler, &call)) {
            stop_script(listener->cheat);
            continue;
        }
        for (int v = 0; v < count; ++v) {
            changed |= values[v] != call.values[v];
            values[v] = call.values[v];
        }
    }
    s.in_field = false;
    if (info->quiet) {
        lua_gc(s.lua, LUA_GCCOLLECT);
    }
    return changed;
}

/* ------------------------------------------------------- pages in the menu */

static const menu_page *find_page(int wanted) {
    for (int i = 0; i < s.page_count; ++i) {
        if (!s.scripts[s.pages[i].cheat].stopped && wanted-- == 0) {
            return &s.pages[i];
        }
    }
    return NULL;
}

int kj_scripts_page_count(void) {
    int count = 0;
    while (find_page(count) != NULL) {
        ++count;
    }
    return count;
}

const char *kj_scripts_page_title(int page) {
    return find_page(page)->title;
}

/* Copies item `index` of the row on top of the stack. */
static void read_cell(lua_State *L, int index, char out[KJ_PAGE_TEXT]) {
    if (lua_geti(L, -1, index) != LUA_TNIL) {
        snprintf(out, KJ_PAGE_TEXT, "%s", luaL_tolstring(L, -1, NULL));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

/* Runs in a protected call, with a page_call as its argument. */
static int run_page(lua_State *L) {
    page_call *call = lua_touserdata(L, 1);

    lua_rawgeti(L, LUA_REGISTRYINDEX, call->page->function);
    lua_sethook(L, out_of_steps, LUA_MASKCOUNT, EVENT_STEPS);
    lua_call(L, 0, 1);
    luaL_argexpected(L, lua_istable(L, -1), 1, "a table of rows");
    while (call->count < call->max && lua_geti(L, 2, call->count + 1) != LUA_TNIL) {
        kj_page_row *row = &call->rows[call->count++];
        *row = (kj_page_row){0};
        if (lua_istable(L, -1)) {
            read_cell(L, 1, row->left);
            read_cell(L, 2, row->right);
        } else {
            snprintf(row->left, sizeof(row->left), "%s", luaL_tolstring(L, -1, NULL));
        }
        lua_settop(L, 2);
    }
    return 0;
}

int kj_scripts_page_rows(int page, kj_page_row *rows, int max) {
    page_call call = {.page = find_page(page), .rows = rows, .max = max};
    if (call.page == NULL || s.current != NO_CHEAT) {
        return 0;
    }
    const int cheat = call.page->cheat;
    if (!protected_call(cheat, run_page, &call)) {
        stop_script(cheat);
        return 0;
    }
    lua_gc(s.lua, LUA_GCCOLLECT);
    return call.count;
}

/* ---------------------------------------------------------------- lifetime */

bool kj_scripts_open(const kj_scripts_config *config) {
    kj_scripts_close();
    s.current = NO_CHEAT;
    s.random = config->seed != 0 ? config->seed : 1; /* 0 would stay 0 */
    snprintf(s.game, sizeof(s.game), "%s", config->game);

    s.memory = malloc(HEAP_BYTES);
    if (s.memory == NULL) {
        kj_log("[cheats] no memory for scripts");
        return false;
    }
    kj_heap_init(&s.heap, s.memory, HEAP_BYTES);
    s.lua = lua_newstate(lua_memory, &s.heap, 1);
    if (s.lua == NULL) {
        kj_scripts_close();
        return false;
    }
    /* Collected at quiet events, and by Lua itself when the heap is full. */
    lua_gc(s.lua, LUA_GCSTOP);
    lua_pushcfunction(s.lua, build_sandbox);
    if (lua_pcall(s.lua, 0, 0, 0) != LUA_OK) {
        kj_log("[cheats] scripts could not start");
        kj_scripts_close();
        return false;
    }
    return true;
}

bool kj_scripts_run(const char *name, const char *source, size_t length, const char *settings,
                    size_t settings_length) {
    if (s.lua == NULL || s.script_count == KJ_SCRIPTS_MAX) {
        kj_log("[cheats] %s is off: %s", name, s.lua == NULL ? "scripts can't run" : "too many");
        return false;
    }
    const int index = s.script_count++;
    s.scripts[index] = (script){0};
    snprintf(s.scripts[index].name, sizeof(s.scripts[index].name), "%s", name);

    script_load load = {
        .source = source,
        .length = length,
        .settings = settings,
        .settings_length = settings_length,
    };
    const int handlers_before = s.handler_count;
    const int pages_before = s.page_count;
    s.loading = true;
    const bool ok = protected_call(index, load_script, &load);
    s.loading = false;
    if (!ok) {
        /* Its handlers would otherwise use up the slots of the next scripts. */
        while (s.handler_count > handlers_before) {
            luaL_unref(s.lua, LUA_REGISTRYINDEX, s.handlers[--s.handler_count].function);
        }
        while (s.page_count > pages_before) {
            luaL_unref(s.lua, LUA_REGISTRYINDEX, s.pages[--s.page_count].function);
        }
        stop_script(index);
    }
    lua_gc(s.lua, LUA_GCCOLLECT);
    if (ok) {
        kj_log("[cheats] %s is on (%u of %u KB used)", name, (unsigned)(s.heap.used / 1024),
               (unsigned)(s.heap.size / 1024));
    }
    return ok;
}

bool kj_scripts_touched_switch(int index) {
    return ((s.touched >> index) & 1u) != 0;
}

bool kj_scripts_in_field(void) {
    return s.in_field;
}

bool kj_scripts_loading(void) {
    return s.loading;
}

/* ------------------------------------------------------- what scripts keep
 *
 * One entry for each script: the length of its name, the name, the length of
 * its bytes as two bytes, low first, and the bytes. */

typedef struct {
    const uint8_t *name;
    size_t name_length;
    const uint8_t *data;
    size_t length;
} kept_entry;

typedef struct {
    uint8_t *out;
    size_t size;
    size_t length;
} kept_output;

static bool next_entry(const uint8_t **at, size_t *left, kept_entry *entry) {
    const uint8_t *p = *at;
    if (*left < 1 || *left < 3u + p[0]) {
        return false;
    }
    entry->name_length = p[0];
    entry->name = p + 1;
    p += 1 + entry->name_length;
    entry->length = p[0] | (size_t)p[1] << 8;
    entry->data = p + 2;
    const size_t whole = 3 + entry->name_length + entry->length;
    if (*left < whole) {
        return false;
    }
    *at += whole;
    *left -= whole;
    return true;
}

static bool entry_is_for(const kept_entry *entry, const char *name) {
    return strlen(name) == entry->name_length && memcmp(entry->name, name, entry->name_length) == 0;
}

/* Runs in a protected call, with a kept_entry or NULL as its argument. */
static int restore_script(lua_State *L) {
    const kept_entry *entry = lua_touserdata(L, 1);
    const script *owner = &s.scripts[s.current];
    size_t length = 0;

    lua_rawgeti(L, LUA_REGISTRYINDEX, owner->globals);
    lua_rawgeti(L, LUA_REGISTRYINDEX, owner->start);
    const char *start = lua_tolstring(L, -1, &length);
    kj_keep_read(L, (const uint8_t *)start, length);
    if (entry->data != NULL) {
        kj_keep_read(L, entry->data, entry->length);
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            lua_pushvalue(L, -2);
            lua_insert(L, -2);
            lua_rawset(L, -5);
        }
        lua_pop(L, 1);
    }
    lua_pushstring(L, "save");
    lua_insert(L, -2);
    lua_rawset(L, 2);
    return 0;
}

/* Remembers the data, for the scripts that are off now or turn off later. */
static void set_kept(const uint8_t *data, size_t length) {
    free(s.kept);
    s.kept_length = 0;
    s.kept = length > 0 ? malloc(length) : NULL;
    if (s.kept != NULL) {
        memcpy(s.kept, data, length);
        s.kept_length = length;
    }
}

void kj_scripts_restore(const uint8_t *data, size_t length) {
    if (s.lua == NULL) {
        return;
    }
    set_kept(data, length);
    for (int i = 0; i < s.script_count; ++i) {
        kept_entry found = {0}, entry;
        const uint8_t *at = s.kept;
        size_t left = s.kept_length;
        while (next_entry(&at, &left, &entry)) {
            if (entry_is_for(&entry, s.scripts[i].name)) {
                found = entry;
            }
        }
        if (!s.scripts[i].stopped && !protected_call(i, restore_script, &found)) {
            stop_script(i);
        }
    }
    lua_gc(s.lua, LUA_GCCOLLECT);
}

static uint8_t *add_entry(kept_output *output, const void *name, size_t name_length,
                          size_t length) {
    uint8_t *p = output->out + output->length;
    *p++ = (uint8_t)name_length;
    memcpy(p, name, name_length);
    p += name_length;
    p[0] = (uint8_t)length;
    p[1] = (uint8_t)(length >> 8);
    output->length += 3 + name_length + length;
    return p + 2;
}

/* Runs in a protected call, with a kept_output as its argument. */
static int keep_script(lua_State *L) {
    kept_output *output = lua_touserdata(L, 1);
    const char *name = s.scripts[s.current].name;
    const size_t head = 3 + strlen(name);
    const size_t left = output->size - output->length;

    push_save(L);
    lua_pushnil(L);
    if (lua_next(L, -2) == 0) {
        return 0; /* it keeps nothing */
    }
    lua_pop(L, 2);
    if (left <= head) {
        return luaL_error(L, "save holds too much");
    }
    uint8_t *start = output->out + output->length + head;
    const size_t length = kj_keep_write(L, -1, start, left - head);
    add_entry(output, name, strlen(name), length);
    return 0;
}

static bool is_running(const kept_entry *entry) {
    for (int i = 0; i < s.script_count; ++i) {
        if (!s.scripts[i].stopped && entry_is_for(entry, s.scripts[i].name)) {
            return true;
        }
    }
    return false;
}

size_t kj_scripts_keep(uint8_t *out, size_t size) {
    kept_output output = {.out = out, .size = size};
    if (s.lua == NULL) {
        return 0;
    }
    for (int i = 0; i < s.script_count; ++i) {
        if (!s.scripts[i].stopped && !protected_call(i, keep_script, &output)) {
            stop_script(i);
        }
    }
    const uint8_t *at = s.kept;
    size_t left = s.kept_length;
    kept_entry entry;
    while (next_entry(&at, &left, &entry)) {
        if (is_running(&entry)) {
            continue;
        }
        if (3 + entry.name_length + entry.length > size - output.length) {
            kj_log("[cheats] no room left to keep what %.*s knew", (int)entry.name_length,
                   (const char *)entry.name);
            continue;
        }
        memcpy(add_entry(&output, entry.name, entry.name_length, entry.length), entry.data,
               entry.length);
    }
    set_kept(out, output.length);
    lua_gc(s.lua, LUA_GCCOLLECT);
    return output.length;
}

void kj_scripts_close(void) {
    if (s.lua != NULL) {
        lua_close(s.lua);
    }
    free(s.kept);
    free(s.memory);
    memset(&s, 0, sizeof(s));
    s.current = NO_CHEAT;
}
