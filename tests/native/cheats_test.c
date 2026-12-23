/* Native tests for cheats.txt, the switches and the script sandbox. */
#include "app/cheats.h"
#include "cheats/scripts.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char s_log[16384];

void kj_log(const char *fmt, ...) {
    const size_t used = strlen(s_log);
    va_list args;
    va_start(args, fmt);
    vsnprintf(s_log + used, sizeof(s_log) - used, fmt, args);
    va_end(args);
}

static bool logged(const char *text) {
    return strstr(s_log, text) != NULL;
}

/* ---------------------------------------------------------------- the list */

static void check_list(const char *text, const char *expected, unsigned rejected) {
    kj_cheats_list list;
    char got[512] = "";

    kj_cheats_parse(text, strlen(text), &list);
    for (int i = 0; i < list.count; ++i) {
        const size_t used = strlen(got);
        snprintf(got + used, sizeof(got) - used, "%s%c ", list.cheats[i].name,
                 list.cheats[i].on ? '+' : '-');
    }
    assert(strcmp(got, expected) == 0);
    assert(list.rejected == rejected);
}

static void test_list(void) {
    check_list("", "", 0);
    check_list("# nothing on\n\n", "", 0);
    check_list("fast_text = on\nset_mode = off\n", "fast_text+ set_mode- ", 0);
    check_list("HM_Without_Move=ON # Fly\r\ntype_hints = on", "hm_without_move+ type_hints+ ", 0);

    /* The last valid line wins and keeps the first one's place. */
    check_list("a = on\nb = on\na = off\n", "a- b+ ", 0);
    check_list("a = on\na = maybe\n", "a+ ", 1);

    /* Settings are the script's business, and a name can't leave the folder. */
    check_list("cap = on\ncap.limit = 30\n", "cap+ ", 0);
    check_list("../save = on\na/b = on\nc d = on\n", "", 2);
    check_list("a_name_that_is_exactly_too_long_ = on\n", "", 1);

    char many[1024] = "";
    for (int i = 0; i < KJ_CHEATS_MAX + 2; ++i) {
        const size_t used = strlen(many);
        snprintf(many + used, sizeof(many) - used, "c%d = on\n", i);
    }
    kj_cheats_list list;
    kj_cheats_parse(many, strlen(many), &list);
    assert(list.count == KJ_CHEATS_MAX && list.rejected == 2);
}

/* ------------------------------------------------------------- the scripts */

static void open_scripts(void) {
    const kj_scripts_config config = {.game = "platinum", .seed = 1};
    s_log[0] = '\0';
    assert(kj_scripts_open(&config));
}

static bool run(const char *name, const char *source, const char *settings) {
    return kj_scripts_run(name, source, strlen(source), settings, strlen(settings));
}

static void test_events(void) {
    open_scripts();
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_EXP));
    assert(
        run("half", "on.exp(function(e) if not e.fought then e.amount = e.full // 2 end end)", ""));
    assert(NitroPort_CheatListens(NITRO_PORT_EVENT_EXP));
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_GIFT));

    int bench[] = {2, 10, 0, 301, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, bench, 5) == 1);
    assert(bench[4] == 150);
    int fighter[] = {0, 10, 1, 301, 301};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, fighter, 5) == 0);
    assert(fighter[4] == 301);

    /* The second script sees the first one's answer. */
    assert(run("twice", "on.exp(function(e) e.amount = e.amount * 2 end)", ""));
    bench[4] = 0;
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, bench, 5) == 1);
    assert(bench[4] == 300);

    /* A port that passes the wrong values changes nothing. */
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, bench, 4) == 0);
    kj_scripts_close();
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_EXP));
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, bench, 5) == 0);
}

static void test_settings(void) {
    open_scripts();
    assert(run("cap",
               "assert(option.limit == 30 and option.hard == true and option.mode == 'gym')\n"
               "assert(option.other == nil)\n"
               "assert(game.id == 'platinum' and game.has('exp') and game.has('fast_text'))\n"
               "assert(not game.has('headbutt'))\n"
               "on.headbutt(function(e) end)\n" /* not in this game: skipped */
               "for i = 1, 1000 do local r = roll(6) assert(r >= 1 and r <= 6) end\n"
               "assert(7 // 2 == 3 and math.floor(2.5) == 2 and math.maxinteger == 2147483647)\n"
               "assert(species.SHINX == 403 and species[403] == 'SHINX')\n"
               "assert(species.BULBASAUR == 1 and species.ARCEUS == 493 and species[999] == nil)\n"
               "assert(item.EXP_SHARE == item.EXP__SHARE and item.MASTER_BALL == 1)\n"
               "assert(move.POUND == 1 and nature.QUIRKY == 24 and type(1) == 'number')\n"
               "set.fast_text = true\n"
               "assert(set.fast_text and not set.set_mode)\n",
               "cap.limit = 30\ncap.hard = on\ncap.mode = gym\ncapital.other = 1\n"));
    assert(logged("no event called headbutt"));
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    kj_cheats_set_switch(NITRO_PORT_CHEAT_FAST_TEXT, false);
}

/* Each of these must fail with `reason`, leave the game's answer alone, and
 * not disturb the script beside it. */
static void check_bad_handler(const char *body, const char *reason) {
    char source[1024];
    int gift[] = {25, 5, 0};

    open_scripts();
    assert(run("good", "on.gift(function(e) e.level = e.level + 1 end)", ""));
    snprintf(source, sizeof(source), "set.always_run = true\non.gift(function(e) %s end)", body);
    assert(run("bad", source, ""));
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN));

    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1);
    if (!logged(reason)) {
        fprintf(stderr, "%s\n  gave: %s\n", body, s_log);
    }
    assert(logged("bad is off") && logged(reason));
    assert(gift[0] == 25 && gift[1] == 6 && gift[2] == 0);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN));

    s_log[0] = '\0';
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1);
    assert(gift[1] == 7 && !logged("bad"));
}

static void test_bad_handlers(void) {
    check_bad_handler("e.species = 494", "species must be from 1 to 493, not 494");
    check_bad_handler("e.species = 7 e.level = 0", "level must be from 1 to 100");
    check_bad_handler("e.species = 7 error('halfway')", "halfway");
    check_bad_handler("e.species = 1.5", "whole number");
    check_bad_handler("e.level = nil", "whole number");
    check_bad_handler("e.egg = true", "egg can't be changed");
    check_bad_handler("e.egg = 1", "true or false");
    check_bad_handler("e.specie = 7", "no value called specie");
    check_bad_handler("e[1] = 7", "no value called ?");
    check_bad_handler("while true do end", "took too long");
    check_bad_handler("local t = {} while true do t[#t + 1] = {} end", "");
    check_bad_handler("local s = 'x' while true do s = s .. s end", "not enough memory");
    check_bad_handler("local function f() return 1 + f() end f()", "not enough memory");
    check_bad_handler("table.sort({3, 2, 1, 5, 4}, function() while true do end end)", "too long");
    check_bad_handler("on.gift(function() end)", "outside of any handler");
    check_bad_handler("math.floor = nil", "can't be changed");
    check_bad_handler("game.id = 'x'", "can't be changed");
    check_bad_handler("table.insert(math, 1)", "can't be changed");
    check_bad_handler("set.no_such = true", "no switch called no_such");
    check_bad_handler("e.species = species.SHINKS", "there is no species called SHINKS");
    check_bad_handler("error(5)", "unknown error");
    check_bad_handler("error({})", "unknown error");
    kj_scripts_close();
}

static void check_bad_script(const char *source, size_t length) {
    open_scripts();
    assert(!kj_scripts_run("bad", source, length, "", 0));
    assert(logged("bad is off"));
    assert(run("good", "on.gift(function(e) e.level = 9 end)", ""));
    int gift[] = {25, 5, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1 && gift[1] == 9);
}

static void test_bad_scripts(void) {
    static const char *const sources[] = {
        "on.gift(",
        "while true do end",
        "on.gift(5)",
        "on.gift(function(e) e.level = 100 end) error('after listening')",
        "for i = 1, 200 do on.gift(function() end) end",
        "\x1bLua",
        "local x = " /* the parser recurses on these */
        "((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((("
        "(((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((("
        "1",
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        check_bad_script(sources[i], strlen(sources[i]));
    }
    check_bad_script("local x = \0 5", 13);

    /* Nothing that opens files, loads code or gets around the limits. */
    static const char *const missing[] = {
        "io",     "os",       "debug",        "package",      "require", "load",
        "string", "dofile",   "loadfile",     "coroutine",    "pcall",   "xpcall",
        "rawset", "rawget",   "setmetatable", "getmetatable", "_G",      "collectgarbage",
        "utf8",   "rawequal", "rawlen",       "warn"};
    open_scripts();
    for (size_t i = 0; i < sizeof(missing) / sizeof(missing[0]); ++i) {
        char source[96];
        snprintf(source, sizeof(source), "assert(%s == nil, '%s')", missing[i], missing[i]);
        assert(run("probe", source, ""));
    }
    assert(run("a", "shared = 5 assert(math.random == nil and ('x').rep == nil)", "") == false);
    assert(run("b", "shared = 5", ""));
    assert(run("c", "assert(shared == nil)", ""));
    kj_scripts_close();
}

static void test_many_events(void) {
    open_scripts();
    assert(run("busy",
               "on.gift(function(e) local t = {} for i = 1, 50 do t[i] = {i} end "
               "e.level = #t log(e.level) end)",
               ""));
    for (int i = 0; i < 20000; ++i) {
        int gift[] = {25, 5, 0};
        assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1 && gift[1] == 50);
    }
    int map[] = {1, 2};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_MAP_ENTER, map, 2) == 0);
    kj_scripts_close();
}

/* --------------------------------------------------------------- the files */

static void write_file(const char *folder, const char *name, const char *text, size_t repeat) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    for (size_t i = 0; i < repeat; ++i) {
        assert(fputs(text, file) >= 0);
    }
    assert(fclose(file) == 0);
}

static void test_files(const char *program) {
    char folder[512], path[600];
    snprintf(folder, sizeof(folder), "%s.d", program);
#ifdef _WIN32
    assert(mkdir(folder) == 0);
#else
    assert(mkdir(folder, 0700) == 0);
#endif

    s_log[0] = '\0';
    kj_cheats_load(folder, "heartgold", 1);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL) && s_log[0] == '\0');

    write_file(folder, "cheats.txt",
               "fast_heal = on\nmissing = on\nset_mode = on\nset_mode = off\n"
               "cap = on\ncap.limit = 12\n",
               1);
    write_file(folder, "cap.lua", "on.gift(function(e) e.level = option.limit end)\n", 1);
    kj_cheats_load(folder, "heartgold", 1);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE));
    assert(logged("no missing.lua") && logged("cap is on"));
    int gift[] = {25, 5, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1 && gift[1] == 12);

    /* A script takes the place of the switch it is named after. */
    write_file(folder, "fast_heal.lua", "set.fast_text = true\n", 1);
    kj_cheats_load(folder, "heartgold", 1);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));

    write_file(folder, "cheats.txt", "fast_text = on\n", 400); /* over the limit */
    kj_cheats_load(folder, "heartgold", 1);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_GIFT));

    static const char *const names[] = {"cheats.txt", "cap.lua", "fast_heal.lua"};
    for (size_t i = 0; i < 3; ++i) {
        snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
        assert(remove(path) == 0);
    }
    assert(rmdir(folder) == 0);
}

int main(int argc, char **argv) {
    assert(argc > 0);
    test_list();
    test_events();
    test_settings();
    test_bad_handlers();
    test_bad_scripts();
    test_many_events();
    test_files(argv[0]);
    puts("cheats: all tests passed");
    return 0;
}
