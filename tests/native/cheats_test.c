/* Native tests for cheats.txt, the switches and the script sandbox. */
#include "app/cheats.h"
#include "cheats_game.h"
#include "cheats/events.h"
#include "cheats/scripts.h"
#include "cheats/state.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
    game_log[0] = '\0';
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

static bool shiny(unsigned trainer_id, unsigned personality) {
    const unsigned mixed = trainer_id ^ personality;
    return ((mixed >> 16) ^ (mixed & 0xFFFFu)) < 8;
}

/* A new look keeps the gender and Ability, which hang on the low byte. */
static void test_personality(void) {
    const unsigned trainer_id = 0x1234ABCDu;
    for (int nature = 0; nature < 25; ++nature) {
        for (int want = 0; want < 2; ++want) {
            char source[96];
            snprintf(source, sizeof(source),
                     "on.wild_made(function(e) e.nature = %d e.shiny = %s end)", nature,
                     want ? "true" : "false");
            open_scripts();
            assert(run("look", source, ""));
            for (unsigned seed = 0; seed < 300; ++seed) {
                const unsigned old = seed * 0x9E3779B1u;
                unsigned personality = old;
                NitroPort_AskWildMade(403, 5, trainer_id, &personality);
                assert((personality & 0xFFu) == (old & 0xFFu));
                assert((int)(personality % 25u) == nature);
                assert(shiny(trainer_id, personality) == (want != 0));
            }
            kj_scripts_close();
        }
    }

    open_scripts();
    assert(run("look", "on.wild_made(function(e) assert(e.nature == 7) end)", ""));
    unsigned personality = 25u * 1000u + 7u;
    assert(!NitroPort_AskWildMade(403, 5, trainer_id, &personality));
    assert(personality == 25u * 1000u + 7u);
    kj_scripts_close();
}

/* Every helper must pass as many values as its event has, in its order. */
static void test_helpers(void) {
    open_scripts();
    assert(run("talk", "log('area', 9, true, nil) log()", ""));
    assert(game_logged("talk: area 9 true nil"));
    assert(run("long", "local t = {} for i = 1, 90 do t[i] = 'long' end log(table.concat(t), 'x')",
               ""));
    assert(NitroPort_AskRepel(1) == 1 && NitroPort_AskShakes(4, 25, 0, 2) == 2);
    assert(run("all",
               "on.repel_check(function(e) e.active = not e.active end)\n"
               "on.repel_end(function(e) print('repel_end') end)\n"
               "on.wild_pick(function(e) assert(e.area == 9 and e.method == method.SURF)\n"
               "  e.species = species.SHINX e.level = e.level + 1 end)\n"
               "on.wild_battle(function(e) assert(e.area == 9 and e.species == 403 and\n"
               "  e.level == 5 and e.shiny and not e.catchable) print('wild_battle') end)\n"
               "on.trainer_party(function(e) assert(e.trainer == 7 and e.ally and e.slot == 1\n"
               "  and e.count == 6) e.level = e.level + 3 end)\n"
               "on.exp(function(e) assert(e.slot == 6 and e.level == 5 and e.fought)\n"
               "  e.amount = e.full * 2 end)\n"
               "on.fainted(function(e) assert(e.side == side.FOE and e.slot == 2 and\n"
               "  e.species == 25) print('fainted') end)\n"
               "on.battle_item(function(e) e.refuse = e.item == item.POTION end)\n"
               "on.ball_try(function(e) e.refuse = not e.shiny end)\n"
               "on.catch_roll(function(e) assert(e.item == 4) e.shakes = 4 end)\n"
               "on.nickname(function(e) e.required = e.species == 25 end)\n"
               "on.battle_end(function(e) assert(e.result == result.CAUGHT and e.wild)\n"
               "  print('battle_end') end)\n"
               "on.item_spend(function(e) assert(e.count == 1) e.keep = e.teaching end)\n"
               "on.level_up(function(e) e.allow = e.slot == 0 end)\n"
               "on.gift(function(e) assert(e.egg) e.level = 1 e.species = 1 end)\n"
               "on.map_enter(function(e) assert(e.map == 3 and e.area == 9)\n"
               "  print('map_enter') end)\n"
               "on.blackout(function(e) print('blackout') end)\n",
               ""));
    assert(NitroPort_AskRepel(0) == 1 && NitroPort_AskRepel(1) == 0);
    int species = 25, level = 5;
    NitroPort_AskWildPick(&species, &level, 9, NITRO_PORT_METHOD_SURF);
    assert(species == 403 && level == 6);
    assert(NitroPort_AskTrainerMon(7, 1, 0, 6, &species, &level) == 1);
    assert(species == 403 && level == 9);
    assert(NitroPort_AskExp(5, 5, 1, 100, 50) == 200);
    assert(NitroPort_AskItemRefused(17) == 1 && NitroPort_AskItemRefused(18) == 0);
    assert(NitroPort_AskBallRefused(4, 25, 0) == 1 && NitroPort_AskBallRefused(4, 25, 1) == 0);
    assert(NitroPort_AskShakes(4, 25, 0, 2) == 4);
    assert(NitroPort_AskNicknameRequired(25) == 1 && NitroPort_AskNicknameRequired(26) == 0);
    assert(NitroPort_AskItemKept(328, 1, 1) == 1 && NitroPort_AskItemKept(328, 1, 0) == 0);
    assert(NitroPort_AskLevelUp(-1, 25, 6) == 1 && NitroPort_AskLevelUp(0, 25, 6) == 0);
    NitroPort_AskGift(&species, &level, 1);
    assert(species == 1 && level == 1);

    static const char *const told[] = {"repel_end",  "wild_battle", "fainted",
                                       "battle_end", "map_enter",   "blackout"};
    NitroPort_TellRepelEnd();
    NitroPort_TellWildBattle(9, 403, 5, 1, 0);
    NitroPort_TellFainted(NITRO_PORT_SIDE_FOE, 1, 25);
    NitroPort_TellBattleEnd(4, 1);
    NitroPort_TellMapEnter(3, 9, 0);
    NitroPort_TellBlackout();
    for (size_t i = 0; i < sizeof(told) / sizeof(told[0]); ++i) {
        assert(game_logged(told[i]));
    }
    assert(!game_logged("all is off") && !game_logged("a mistake in the port"));

    /* Link and Battle Frontier battles: the game answers for itself. */
    kj_cheats_set_switch(NITRO_PORT_CHEAT_FAST_TEXT, true);
    NitroPort_CheatPause(1);
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_EXP) && NitroPort_AskShakes(4, 25, 0, 2) == 2);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    NitroPort_CheatPause(0);
    assert(NitroPort_AskShakes(4, 25, 0, 2) == 4 && NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    kj_cheats_set_switch(NITRO_PORT_CHEAT_FAST_TEXT, false);
    kj_scripts_close();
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
    assert(game_logged("no event called headbutt"));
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
    if (!game_logged(reason)) {
        fprintf(stderr, "%s\n  gave: %s\n", body, game_log);
    }
    assert(game_logged("bad is off") && game_logged(reason));
    assert(gift[0] == 25 && gift[1] == 6 && gift[2] == 0);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN));

    game_log[0] = '\0';
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1);
    assert(gift[1] == 7 && !game_logged("bad"));
}

/* HeartGold and SoulSilver have more items than Platinum. */
static void test_item_range(void) {
    static const char source[] = "on.item_found(function(e) e.item = item.HEAVY_BALL end)";
    static const char *const games[] = {"heartgold", "platinum"};
    for (int g = 0; g < 2; ++g) {
        const kj_scripts_config config = {.game = games[g], .seed = 1};
        int item = 17, count = 1;
        game_log[0] = '\0';
        assert(kj_scripts_open(&config));
        assert(run("balls", source, ""));
        NitroPort_AskItemFound(7000, 0, &item, &count);
        assert(item == (g == 0 ? 495 : 17));
        assert(game_logged("Platinum has no item 495") == (g == 1));
        kj_scripts_close();
    }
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
    assert(game_logged("bad is off"));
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
    int map[] = {1, 2, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_MAP_ENTER, map, 3) == 0);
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

    game_log[0] = '\0';
    kj_cheats_load(folder, "heartgold", 1);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL) && game_log[0] == '\0');

    write_file(folder, "cheats.txt",
               "fast_heal = on\nmissing = on\nset_mode = on\nset_mode = off\n"
               "cap = on\ncap.limit = 12\n",
               1);
    write_file(folder, "cap.lua", "on.gift(function(e) e.level = option.limit end)\n", 1);
    kj_cheats_load(folder, "heartgold", 1);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE));
    assert(game_logged("no missing.lua") && game_logged("cap is on"));
    int gift[] = {25, 5, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1 && gift[1] == 12);

    /* A script takes the place of the switch it is named after. */
    write_file(folder, "fast_heal.lua", "set.fast_text = true\n", 1);
    kj_cheats_load(folder, "heartgold", 1);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));

    write_file(folder, "cheats.txt", "fast_text = on\n", 800); /* over the limit */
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

/* run_host.py links with --wrap=fopen: on the console an open that finds
 * nothing costs ~33 ms, so the loader must not try names it can rule out. */
static int lua_opens, lua_missing;
FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode) {
    FILE *file = __real_fopen(path, mode);
    const size_t length = strlen(path);
    if (length > 4 && strcmp(path + length - 4, ".lua") == 0) {
        ++lua_opens;
        lua_missing += file == NULL;
    }
    return file;
}

static bool change(const char *name, bool on) {
    kj_cheats_list changes = {.count = 1};
    snprintf(changes.cheats[0].name, sizeof(changes.cheats[0].name), "%s", name);
    changes.cheats[0].on = on;
    lua_opens = lua_missing = 0;
    return kj_cheats_change(&changes);
}

static int next_level(void) {
    int gift[] = {25, 5, 0};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3) == 1);
    return gift[1];
}

static void test_switch_changes(const char *program) {
    char folder[512], path[600], name[32];
    snprintf(folder, sizeof(folder), "%s.switches", program);
#ifdef _WIN32
    assert(mkdir(folder) == 0);
#else
    assert(mkdir(folder, 0700) == 0);
#endif
    write_file(folder, "cheats.txt",
               "fast_walk = on\nfast_heal = on\nset_mode = on\ncount = on\ncount.from = 10\n", 1);
    write_file(folder, "count.lua",
               "local n = option.from\nset.fast_text = true\n"
               "local hints = set.type_hints\n"
               "on.gift(function(e) n = n + 1 e.level = n end)\n",
               1);
    lua_opens = lua_missing = 0;
    kj_cheats_load(folder, "heartgold", 1);
    assert(lua_opens == 1 && lua_missing == 0);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_WALK) &&
           NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE));
    assert(next_level() == 11 && next_level() == 12);

    /* A built-in switch: the script runs on, and the file has the change. */
    assert(change("fast_walk", false) && lua_opens == 0);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_WALK));
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL) && next_level() == 13);
    assert(change("always_run", true) && lua_opens == 0);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN) && next_level() == 14);

    /* One that the script set, or read while it started, starts it again. */
    assert(change("fast_text", false) && lua_opens == 1 && lua_missing == 0);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT) && next_level() == 11);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_WALK));
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN));
    assert(change("type_hints", true) && lua_opens == 1 && next_level() == 11);

    /* New settings count, also when only a switch changed with them. */
    kj_setting settings[KJ_SETTINGS_MAX];
    lua_opens = 0;
    assert(kj_cheats_settings("fast_heal", settings) == 0 && lua_opens == 0);
    settings[0] = (kj_setting){0};
    assert(kj_cheats_write_settings("count", settings, 0));
    assert(change("fast_heal", false) && lua_opens == 1 && next_level() == 11);
    assert(change("fast_heal", true) && lua_opens == 0 && next_level() == 12);

    /* A script put in the folder since then replaces the switch: the menu
     * lists the folder when it opens. */
    write_file(folder, "set_mode.lua", "set.fast_heal = false\n", 1);
    kj_cheats_list list;
    assert(kj_cheats_list_all(&list));
    assert(change("set_mode", true) && lua_opens == 2 && lua_missing == 0);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));

    /* More scripts than the listing holds: every name is tried again. */
    for (int i = 0; i < 200; ++i) {
        snprintf(name, sizeof(name), "extra%d.lua", i);
        write_file(folder, name, "", 1);
    }
    kj_cheats_load(folder, "heartgold", 1);
    assert(next_level() == 11 && NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_WALK) == 0);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_ALWAYS_RUN));

    for (int i = 0; i < 200; ++i) {
        snprintf(path, sizeof(path), "%s/extra%d.lua", folder, i);
        assert(remove(path) == 0);
    }
    static const char *const names[] = {"cheats.txt", "count.lua", "set_mode.lua"};
    for (size_t i = 0; i < 3; ++i) {
        snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
        assert(remove(path) == 0);
    }
    assert(rmdir(folder) == 0);
    kj_scripts_close();
    kj_state_close();
}

static void test_battle_and_field_helpers(void) {
    open_scripts();
    assert(NitroPort_AskEggCycleDone(255, 255) == 1 && NitroPort_AskEggCycleDone(240, 230) == 0);
    assert(NitroPort_AskDamage(0, 1, 33, 25, 50, 0, 12) == 12 && NitroPort_AskEscape(0) == 0);
    assert(run("rules",
               "on.battle_start(function(e) assert(e.wild and e.trainer == 0 and e.double)\n"
               "  print('battle_start') end)\n"
               "on.turn_start(function(e) assert(e.turn == 1) print('turn_start') end)\n"
               "on.accuracy(function(e) assert(e.side == side.PLAYER and e.target == side.FOE\n"
               "  and e.move == move.TACKLE and e.chance == 166) e.chance = 0 end)\n"
               "on.critical(function(e) e.critical = not e.critical end)\n"
               "on.damage(function(e) assert(e.species == 25 and e.critical)\n"
               "  if e.target == side.FOE then e.amount = e.hp else e.amount = 1 end end)\n"
               "on.pp_spend(function(e) if e.side == side.PLAYER then e.amount = 0 end end)\n"
               "on.run_try(function(e) e.escapes = true end)\n"
               "on.obey(function(e) assert(e.level == 70) e.limit = 100 end)\n"
               "on.prize_money(function(e) if e.won then e.amount = e.amount * 2 end end)\n"
               "on.ev_gain(function(e) assert(e.slot == 1)\n"
               "  if e.stat ~= stat.SPEED then e.amount = 0 end end)\n"
               "on.friendship(function(e) if e.amount < 0 then e.amount = 0 end end)\n"
               "on.encounter(function(e) e.met = e.method == method.GRASS and e.met end)\n"
               "on.fishing_bite(function(e) e.bites = true end)\n"
               "on.step(function(e) assert(e.map == 3 and e.x == 4 and e.y == 5)\n"
               "  print('step') end)\n"
               "on.egg_cycle(function(e) e.steps = 10 end)\n"
               "on.shop_price(function(e) assert(e.item == item.POTION) e.price = 1 end)\n",
               ""));
    NitroPort_TellBattleStart(1, 0, 1);
    NitroPort_TellTurnStart(1);
    NitroPort_TellStep(3, 4, 5);
    assert(game_logged("battle_start") && game_logged("turn_start") && game_logged("rules: step"));
    assert(NitroPort_AskAccuracy(0, 1, 33, 166) == 0);
    assert(NitroPort_AskCritical(0, 1, 33, 1) == 0 && NitroPort_AskCritical(1, 0, 33, 0) == 1);
    assert(NitroPort_AskDamage(0, 1, 33, 25, 50, 1, 12) == 50);
    assert(NitroPort_AskDamage(1, 0, 33, 25, 50, 1, 12) == 1);
    assert(NitroPort_AskPpSpend(0, 33, 2) == 0 && NitroPort_AskPpSpend(1, 33, 2) == 2);
    assert(NitroPort_AskEscape(0) == 1 && NitroPort_AskObeyLimit(70, 10) == 100);
    assert(NitroPort_AskPrizeMoney(1, 500) == 1000 && NitroPort_AskPrizeMoney(0, 500) == 500);
    assert(NitroPort_AskEvGain(0, 3, 2) == 2 && NitroPort_AskEvGain(0, 1, 2) == 0);
    assert(NitroPort_AskFriendship(25, 70, -5) == 0 && NitroPort_AskFriendship(25, 70, 3) == 3);
    assert(NitroPort_AskEncounter(0, 30, 1) == 1 && NitroPort_AskEncounter(1, 30, 1) == 0);
    assert(NitroPort_AskBite(0) == 1 && NitroPort_AskShopPrice(17, 300) == 1);
    assert(NitroPort_AskEggCycleDone(9, 255) == 0 && NitroPort_AskEggCycleDone(240, 255) == 1);
    assert(!game_logged("is off"));
    kj_scripts_close();
}

/* ----------------------------------------------------- what scripts keep */

static const char COUNTER[] =
    "save.n = 0 save.name = 'new'\n"
    "on.repel_end(function() save.n = save.n + 1 save.name = nil save.deep = {[-5] = {1.5, true}} "
    "end)\n"
    "on.blackout(function() log('n', save.n, save.name, save.deep and save.deep[-5][1]) end)\n";

static bool counts(const char *text) {
    game_log[0] = '\0';
    NitroPort_TellBlackout();
    return game_logged(text) && !game_logged("is off");
}

static void test_keeping(void) {
    static uint8_t bytes[KJ_STATE_BYTES], again[KJ_STATE_BYTES];
    open_scripts();
    assert(run("counter", COUNTER, "") && counts("n 0 new nil"));
    NitroPort_TellRepelEnd();
    NitroPort_TellRepelEnd();
    assert(counts("n 2 nil 1.5"));
    const size_t length = kj_scripts_keep(bytes, sizeof(bytes));
    assert(length > 0);
    NitroPort_TellRepelEnd();
    kj_scripts_restore(bytes, length);
    assert(counts("n 2 new 1.5")); /* what is missing starts as the file says */
    kj_scripts_restore(NULL, 0);
    assert(counts("n 0 new nil"));

    /* Off today: another script's save doesn't lose it. */
    open_scripts();
    assert(run("other", "save.x = 1", ""));
    kj_scripts_restore(bytes, length);
    const size_t both = kj_scripts_keep(again, sizeof(again));
    assert(both > length);
    open_scripts();
    assert(run("counter", COUNTER, ""));
    kj_scripts_restore(again, both);
    assert(counts("n 2 new 1.5"));

    /* Bytes from a broken card may turn the script off, and nothing more. */
    for (size_t cut = 0; cut < length; ++cut) {
        open_scripts();
        assert(run("counter", COUNTER, ""));
        kj_scripts_restore(bytes, cut);
        NitroPort_TellBlackout();
    }
    for (size_t at = 0; at < length; ++at) {
        for (int value = 0; value < 256; value += 5) {
            memcpy(again, bytes, length);
            again[at] = (uint8_t)value;
            open_scripts();
            assert(run("counter", COUNTER, ""));
            kj_scripts_restore(again, length);
            NitroPort_TellBlackout();
            kj_scripts_keep(again, sizeof(again));
        }
    }

    static const char *const bad[] = {
        "save.f = print",
        "save = 3",
        "local t = {} t.t = t save.t = t",
        "save[true] = 1",
        "save.s = ('x'):rep(256)",
        "for i = 1, 5000 do save[i] = i end",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        char source[200];
        snprintf(source, sizeof(source), "on.blackout(function() %s end)", bad[i]);
        open_scripts();
        assert(run("bad", source, "") && run("good", "save.x = 1", ""));
        NitroPort_TellBlackout();
        assert(kj_scripts_keep(bytes, sizeof(bytes)) > 0 && game_logged("bad is off"));
        assert(!game_logged("good is off"));
    }
    kj_scripts_close();
}

static bool finds(unsigned trainer, unsigned counter, unsigned checksum, kj_state_match match,
                  const char *text) {
    const kj_state_key key = {trainer, counter, checksum};
    const uint8_t *data;
    size_t length;
    return kj_state_find(&key, &data, &length) == match && length == strlen(text) &&
           (length == 0 || memcmp(data, text, length) == 0);
}

static bool store(unsigned trainer, unsigned counter, unsigned checksum, const char *text) {
    const kj_state_key key = {trainer, counter, checksum};
    return kj_state_store(&key, (const uint8_t *)text, strlen(text));
}

static void test_state_file(const char *program) {
    char path[600], other[640];
    static uint8_t whole[1024];
    snprintf(path, sizeof(path), "%s.dat", program);
    snprintf(other, sizeof(other), "%s.new", path);
    remove(path);
    remove(other);

    assert(!store(1, 1, 1, "x") && finds(1, 1, 1, KJ_STATE_NONE, ""));
    assert(kj_state_open(path) && finds(1, 1, 1, KJ_STATE_NONE, ""));
    assert(store(1, 5, 50, "five") && store(1, 6, 60, "six") && store(2, 1, 10, "someone"));
    assert(kj_state_open(path));
    assert(finds(1, 5, 50, KJ_STATE_EXACT, "five") && finds(1, 6, 60, KJ_STATE_EXACT, "six"));
    assert(finds(1, 9, 90, KJ_STATE_EARLIER, "six") && finds(1, 4, 40, KJ_STATE_LATER, ""));
    assert(finds(1, 6, 61, KJ_STATE_EARLIER, "five") && finds(3, 9, 90, KJ_STATE_NONE, ""));
    assert(store(1, 6, 60, "SIX") && finds(1, 6, 60, KJ_STATE_EXACT, "SIX"));

    /* Cut short anywhere, or with any byte changed, it gives what is whole. */
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    const size_t length = fread(whole, 1, sizeof(whole), file);
    assert(length > 0 && length < sizeof(whole) && fclose(file) == 0);
    for (size_t i = 0; i < 2 * length; ++i) {
        file = fopen(path, "wb");
        assert(file != NULL);
        const bool cut = i < length;
        whole[i % length] ^= cut ? 0 : 0x41;
        fwrite(whole, 1, cut ? i : length, file);
        assert(fclose(file) == 0);
        whole[i % length] ^= cut ? 0 : 0x41;
        assert(kj_state_open(path));
        assert(finds(1, 5, 50, KJ_STATE_EXACT, "five") || finds(1, 5, 50, KJ_STATE_NONE, "") ||
               finds(1, 5, 50, KJ_STATE_LATER, ""));
    }

    /* The power went after the old file was removed. */
    assert(store(1, 7, 70, "seven") && rename(path, other) == 0 && kj_state_open(path));
    assert(finds(1, 7, 70, KJ_STATE_EXACT, "seven"));

    for (unsigned i = 0; i < KJ_STATE_RECORDS + 2; ++i) {
        assert(store(4, 10 + i, i, "new"));
    }
    assert(kj_state_open(path));
    assert(finds(1, 7, 70, KJ_STATE_NONE, "") && finds(4, 11, 1, KJ_STATE_LATER, ""));
    assert(finds(4, 12, 2, KJ_STATE_EXACT, "new") && finds(4, 19, 9, KJ_STATE_EXACT, "new"));
    kj_state_close();
    remove(path);
    remove(other);
}

static void test_lookups(void) {
    game_party[0] = (NitroPortCheatMon){.personality = 0xFFFFFFFFu, .species = 403, .level = 9};
    game_party_count = 1;
    game_badges = 3;
    open_scripts();
    assert(run("look",
               "on.blackout(function() assert(#party == 1 and party[1].id == -1)\n"
               "  assert(party[1].species == species.SHINX and not party[1].egg)\n"
               "  assert(party[0] == nil and party[2] == nil and party[7] == nil)\n"
               "  assert(not party.to_box(1) and badges() == 3)\n"
               "  assert(bag.count(item.POTION) == 3 and not bag.has_ball())\n"
               "  assert(first_stage(species.LUXRAY) == species.SHINX) print('all good') end)",
               ""));
    NitroPort_TellBlackout();
    assert(game_logged("all good") && !game_logged("is off"));
    static const char *const bad[] = {"party[1] = 1",      "bag.x = 1",         "party.to_box(2)",
                                      "bag.count(0)",      "first_stage(494)",  "party.heels()",
                                      "bag.add(0)",        "bag.add(17, 1000)", "bag.add_money(-1)",
                                      "repel.steps = 251", "repel.step = 1"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        char source[200];
        snprintf(source, sizeof(source), "on.blackout(function() %s end)", bad[i]);
        open_scripts();
        assert(run("bad", source, ""));
        NitroPort_TellBlackout();
        assert(game_logged("bad is off"));
    }
    open_scripts();
    assert(run("act",
               "on.blackout(function() assert(bag.add(17) and bag.add(18, 4) and not bag.add(1))\n"
               "  bag.add_money(50) assert(bag.money() == 50) party.heal() repel.steps = 9\n"
               "  assert(repel.steps == 9) print('acted') end)\n"
               "on.turn_start(function() assert(bag.money() == 50) bag.add(17) end)",
               ""));
    NitroPort_TellBlackout();
    assert(game_logged("acted") && game_added == 5 && game_heals == 1 && game_steps == 9);
    NitroPort_TellTurnStart(1); /* not in the middle of a battle */
    assert(game_logged("act is off") && game_added == 5);
    open_scripts();
    assert(!run("early", "local n = #party", "") && !run("early", "badges()", ""));
    kj_scripts_close();
    game_party_count = 0;
    game_badges = 0;
}

static size_t read_text(const char *folder, const char *name, const char *ending, char *text,
                        size_t size) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s%s", folder, name, ending);
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    const size_t length = fread(text, 1, size - 1, file);
    assert(feof(file) && fclose(file) == 0);
    text[length] = '\0';
    return length;
}

/* A whole run: the first one in an area, families, shinies, death and saves. */
static void test_nuzlocke(const char *folder) {
    static char source[8192];
    static uint8_t bytes[KJ_STATE_BYTES];
    assert(read_text(folder, "nuzlocke", ".lua", source, sizeof(source)) > 0);
    game_party[0] = (NitroPortCheatMon){.personality = 11, .species = 25, .level = 9, .hp = 9};
    game_party[1] = (NitroPortCheatMon){.personality = 22, .species = 404, .level = 9, .hp = 9};
    game_party_count = 2;
    game_balls = 0;
    open_scripts();
    assert(run("nuzlocke", source, ""));

    /* Nothing counts before the first ball. */
    NitroPort_TellWildBattle(7, 16, 3, 0, 1);
    NitroPort_TellFainted(NITRO_PORT_SIDE_PLAYER, 0, 25);
    NitroPort_TellBattleEnd(1, 1);
    NitroPort_TellMapEnter(1, 7, 1);
    assert(game_party_count == 2);

    game_balls = 1;
    NitroPort_TellWildBattle(7, 405, 3, 0, 1); /* a family in the party */
    assert(NitroPort_AskBallRefused(4, 405, 0) == 1 && NitroPort_AskShakes(4, 405, 0, 4) == 0);
    NitroPort_TellBattleEnd(1, 1);
    NitroPort_TellWildBattle(7, 16, 3, 0, 1); /* the area is still open */
    assert(NitroPort_AskBallRefused(4, 16, 0) == 0 && NitroPort_AskShakes(4, 16, 0, 4) == 4);
    NitroPort_TellBattleEnd(4, 1);
    const size_t length = kj_scripts_keep(bytes, sizeof(bytes));
    NitroPort_TellWildBattle(7, 19, 3, 0, 1); /* and now it isn't */
    assert(NitroPort_AskBallRefused(4, 19, 0) == 1);
    NitroPort_TellBattleEnd(1, 1);
    NitroPort_TellWildBattle(7, 19, 3, 1, 1); /* shiny */
    assert(NitroPort_AskBallRefused(4, 19, 1) == 0);
    NitroPort_TellBattleEnd(1, 1);
    NitroPort_TellWildBattle(8, 16, 3, 0, 1); /* caught before */
    assert(NitroPort_AskBallRefused(4, 16, 0) == 1);
    NitroPort_TellBattleEnd(1, 1);

    /* Dead, healed or not, and boxed at the next door but not before. */
    NitroPort_TellFainted(NITRO_PORT_SIDE_FOE, 1, 404);
    NitroPort_TellFainted(NITRO_PORT_SIDE_PLAYER, 0, 25);
    NitroPort_TellMapEnter(2, 8, 0);
    assert(game_party_count == 2);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(game_party_count == 1 && game_party[0].personality == 22);
    NitroPort_TellFainted(NITRO_PORT_SIDE_PLAYER, 0, 404);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(game_party_count == 1);

    /* A reset takes back the deaths, and not what was saved. */
    game_party[1] = (NitroPortCheatMon){.personality = 11, .species = 25, .level = 9, .hp = 9};
    game_party_count = 2;
    kj_scripts_restore(bytes, length);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(game_party_count == 2);
    NitroPort_TellWildBattle(7, 19, 3, 0, 1);
    assert(NitroPort_AskBallRefused(4, 19, 0) == 1);
    game_party[1].hp = 0; /* poison */
    NitroPort_TellStep(1, 1, 1);
    game_party[1].hp = 9;
    NitroPort_TellMapEnter(2, 8, 1);
    assert(game_party_count == 1 && !game_logged("is off"));
    kj_scripts_close();
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        kj_cheats_set_switch(i, false);
    }
    game_party_count = 0;
    game_balls = 0;
}

/* The cheats people get: each must load in every game, and survive each event. */
static void ask_new_events(int i) {
    int level = 1 + i % 100, move = i % 467 + 1, item = i % 400, count = 1,
        moves[4] = {33, 0, 0, 0};
    NitroPortNewMon made = {
        .origin = i % 4, .species = i, .level = level, .trainer_id = 77, .personality = 9u * i};

    assert(NitroPort_AskEvolution(i, level, item, 0, 0) <= 493);
    NitroPort_AskLearnMove(i, 0, &level, &move);
    NitroPort_AskTm(i, 0, i % 92 + 1, i & 1, 0);
    NitroPort_AskPokemonMade(&made);
    NitroPort_AskMoveset(i % 4, 7, i, 1 + i % 100, moves, &item);
    assert(moves[0] != 0);
    item = 17;
    NitroPort_AskItemFound(7000 + i, i & 1, &item, &count);
    NitroPort_AskItemGiven(i << 16 | 3, &item, &count);
    NitroPort_AskHeldItem(i, 5, 0);
    NitroPort_AskEffectChance(i & 1, ~i & 1, move, i % 101);
    NitroPort_AskStatusRefused(i & 1, ~i & 1, move, i % 6, i % 3);
    NitroPort_TellSwitchIn(i & 1, i % 6, i, 5, 20);
    NitroPort_AskTrainerAi(7, 1, (unsigned)i);
    NitroPort_AskTrainerItem(7, i & 3, 0);
    NitroPort_TellKeys(1u << (i % 10), i & 1 ? 2 : 0);
    NitroPort_AskHour(i % 24);
    NitroPort_AskWeather(3, i % 6);
    NitroPort_AskBadge(1 + i % 8, 0);
    NitroPort_AskCoinsWon(i * 100);
    NitroPort_AskBerryGrowth();
    NitroPort_AskSafariBalls(30);
    NitroPort_AskRoamerHere(243);
    NitroPort_AskSwarm(20, i % 20);
    NitroPort_AskStarter(i % 3, i);
    NitroPort_AskTrainerSees(i % 9, i & 1, ~i & 1);
}

static void ask_everything(void) {
    for (int i = 1; i <= 493; ++i) {
        int species = i, level = 1 + i % 100;
        unsigned personality = (unsigned)i * 0x9E3779B1u;
        NitroPort_AskRepel(i & 1);
        NitroPort_AskWildPick(&species, &level, 9, NITRO_PORT_METHOD_GRASS);
        NitroPort_AskWildMade(species, level, 1, &personality);
        NitroPort_TellWildBattle(9, species, level, 0, 1);
        NitroPort_AskTrainerMon(7, i & 1, 0, 6, &species, &level);
        NitroPort_AskExp(0, level, i & 1, 200000, (i & 1) != 0 ? 200000 : 0);
        NitroPort_AskLevelUp(0, species, 1 + i % 100);
        NitroPort_AskItemRefused(17);
        NitroPort_AskBallRefused(4, species, 0);
        NitroPort_AskShakes(4, species, 0, 1);
        NitroPort_AskNicknameRequired(species);
        NitroPort_AskItemKept(328, 1, 1);
        NitroPort_AskGift(&species, &level, i & 1);
        NitroPort_TellBattleStart(i & 1, 7, 0);
        NitroPort_TellTurnStart(i);
        NitroPort_AskAccuracy(i & 1, ~i & 1, i % 467 + 1, 1 + i);
        NitroPort_AskCritical(i & 1, ~i & 1, i % 467 + 1, i & 1);
        NitroPort_AskDamage(i & 1, ~i & 1, i % 467 + 1, i, 1 + i, i & 1, 1 + i);
        NitroPort_AskPpSpend(i & 1, i % 467 + 1, 1);
        NitroPort_AskEscape(i & 1);
        NitroPort_AskObeyLimit(1 + i % 100, 10);
        NitroPort_AskPrizeMoney(i & 1, 999999);
        NitroPort_AskEvGain(0, i % 6, 24);
        NitroPort_AskFriendship(i, i & 255, i & 1 ? -20 : 3);
        NitroPort_AskEncounter(i & 1, 30, i & 1);
        NitroPort_AskBite(i & 1);
        NitroPort_TellStep(3, i, i);
        NitroPort_AskEggCycleDone(i & 255, 255);
        NitroPort_AskShopPrice(17, 1 + i * 2000);
        ask_new_events(i);
        NitroPort_TellFainted(i & 1, 0, species);
        NitroPort_TellMapEnter(3, 9, i & 1);
        NitroPort_TellBlackout();
        NitroPort_TellBattleEnd(1, 1);
    }
}

static int lines_with(const char *text, const char *start) {
    int count = 0;
    for (const char *at = text; (at = strstr(at, start)) != NULL; at += strlen(start)) {
        ++count;
    }
    return count;
}

/* Every `--@` line is understood, the script reads no setting without one, and
 * the list has each at its usual value. */
static void check_declared(const char *name, const char *source, const char *list) {
    kj_setting settings[KJ_SETTINGS_MAX];
    char line[KJ_SETTING_NAME + KJ_SETTING_VALUE + 64], value[KJ_SETTING_VALUE];
    const int count = kj_settings_read(name, source, strlen(source), "", 0, settings);

    assert(lines_with(source, "\n--@ group = ") == 1);
    assert(count == lines_with(source, "\n--@ ") - 1);
    for (const char *at = source; (at = strstr(at, "option.")) != NULL;) {
        at += strlen("option.");
        const size_t length = strspn(at, "abcdefghijklmnopqrstuvwxyz_");
        bool found = false;
        for (int i = 0; i < count; ++i) {
            found = found || (strlen(settings[i].name) == length &&
                              strncmp(settings[i].name, at, length) == 0);
        }
        assert(found);
    }
    for (int i = 0; i < count; ++i) {
        kj_setting_text(&settings[i], value);
        snprintf(line, sizeof(line), "\n%.31s.%.15s = %.23s\n", name, settings[i].name, value);
        if (strstr(list, line) == NULL) {
            fprintf(stderr, "not in the list:%s", line);
        }
        assert(strstr(list, line) != NULL);
    }
    snprintf(line, sizeof(line), "\n%s.", name);
    assert(lines_with(list, line) == count);
}

static void test_shipped(const char *folder) {
    static const char *const games[] = {"heartgold", "soulsilver", "platinum"};
    DIR *directory = opendir(folder);
    assert(directory != NULL);
    int count = 0;
    for (struct dirent *entry; (entry = readdir(directory)) != NULL;) {
        const char *dot = strrchr(entry->d_name, '.');
        if (dot == NULL || strcmp(dot, ".lua") != 0) {
            continue;
        }
        char path[600], name[64], source[8192];
        snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        snprintf(name, sizeof(name), "%.*s", (int)(dot - entry->d_name), entry->d_name);
        FILE *file = fopen(path, "rb");
        assert(file != NULL);
        const size_t length = fread(source, 1, sizeof(source) - 1, file);
        assert(length > 0 && feof(file));
        assert(fclose(file) == 0);
        source[length] = '\0';
        for (size_t g = 0; g < sizeof(games) / sizeof(games[0]); ++g) {
            const kj_scripts_config config = {.game = games[g], .seed = 7};
            game_log[0] = '\0';
            assert(kj_scripts_open(&config));
            const bool loaded = run(name, source, "");
            if (!loaded) {
                fprintf(stderr, "%s: %s\n", name, game_log);
            }
            assert(loaded);
            ask_everything();
            if (game_logged("is off")) {
                puts(game_log);
            }
            assert(!game_logged("is off"));
            kj_scripts_close();
        }
        char listed[80];
        static char text[8192 + 1];
        snprintf(listed, sizeof(listed), "\n%s = off\n", name);
        assert(read_text(folder, "cheats", ".txt", text, sizeof(text)) > 0);
        assert(strstr(text, listed) != NULL);
        check_declared(name, source, text);
        ++count;
    }
    assert(closedir(directory) == 0);
    assert(count > 0);
}

/* The guides name everything there is, and each example in them works. */
static void test_guides(const char *folder) {
    static const char *const games[] = {"heartgold", "soulsilver", "platinum"};
    static const char start[] = "```lua\n";
    static char guide[32768], switches[32768], example[4096];
    char name[64];
    int examples = 0;

    assert(read_text(folder, "SCRIPTING", ".md", guide, sizeof(guide)) > 0);
    assert(read_text(folder, "README", ".md", switches, sizeof(switches)) > 0);
    for (int i = 0; i < NITRO_PORT_EVENT_COUNT; ++i) {
        snprintf(name, sizeof(name), "| `%s`", kj_event_get(i)->name);
        const char *row = strstr(guide, name);
        assert(row != NULL);
        const size_t length = strcspn(row, "\n");
        for (size_t f = 0; f < kj_event_field_count(kj_event_get(i)); ++f) {
            const char *field = kj_event_get(i)->fields[f].name;
            snprintf(name, sizeof(name), "`%s`", field);
            const char *found = strstr(row, name);
            const bool in_range = strncmp(field, "move", 4) == 0 && strlen(field) == 5;
            assert(in_range || (found != NULL && found < row + length));
        }
    }
    static char text[8192 + 1];
    kj_cheats_list list;
    kj_cheats_parse(text, read_text(folder, "cheats", ".txt", text, sizeof(text)), &list);
    for (int i = 0; i < list.count; ++i) {
        snprintf(name, sizeof(name), "`%s`", list.cheats[i].name);
        assert(strstr(switches, name) != NULL);
    }
    for (const char *at = guide; (at = strstr(at, start)) != NULL; ++examples) {
        at += strlen(start);
        const char *end = strstr(at, "```");
        assert(end != NULL && (size_t)(end - at) < sizeof(example));
        snprintf(example, sizeof(example), "%.*s", (int)(end - at), at);
        for (size_t g = 0; g < sizeof(games) / sizeof(games[0]); ++g) {
            const kj_scripts_config config = {.game = games[g], .seed = 7};
            game_log[0] = '\0';
            assert(kj_scripts_open(&config));
            assert(run("example", example, ""));
            ask_everything();
            assert(!game_logged("is off"));
            kj_scripts_close();
        }
    }
    assert(examples > 0);
}

/* The list people copy must fit, name real cheats, and work with all of them on.
 * D2: save_backups ships on; every other switch starts off. */
static void test_shipped_list(const char *folder) {
    static char text[8192 + 1], source[8192];
    kj_cheats_list list;
    const size_t length = read_text(folder, "cheats", ".txt", text, sizeof(text));
    assert(length > 0);
    kj_cheats_parse(text, length, &list);
    assert(list.rejected == 0 && list.count > 0);
    open_scripts();
    for (int i = 0; i < list.count; ++i) {
        if (strcmp(list.cheats[i].name, "save_backups") == 0) {
            assert(list.cheats[i].on);
        } else {
            assert(!list.cheats[i].on);
        }
        if (kj_cheats_find_switch(list.cheats[i].name) < 0) {
            assert(read_text(folder, list.cheats[i].name, ".lua", source, sizeof(source)) > 0);
            assert(run(list.cheats[i].name, source, text));
        }
    }
    NitroPort_AskPrizeMoney(1, 100);
    NitroPort_AskShopPrice(17, 300);
    assert(!game_logged("is off"));
    kj_scripts_close();
}

/* No two species may be swapped for the same one, whatever the seed. */
static void test_random_species(const char *folder) {
    char path[600], source[8192], settings[64];
    snprintf(path, sizeof(path), "%s/random_species.lua", folder);
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    source[fread(source, 1, sizeof(source) - 1, file)] = '\0';
    assert(fclose(file) == 0);
    for (int seed = 0; seed < 600; ++seed) {
        snprintf(settings, sizeof(settings), "random_species.seed = %d\n", seed);
        open_scripts();
        assert(run("random_species", source, settings));
        bool seen[494] = {false};
        for (int i = 1; i <= 493; ++i) {
            int species = i, level = 5;
            NitroPort_AskWildPick(&species, &level, 9, 0);
            assert(!seen[species] && level == 5);
            seen[species] = true;
        }
        kj_scripts_close();
    }
}

static bool text_is(const unsigned short *text, const char *expected) {
    unsigned short codes[NITRO_PORT_TEXT_MAX];
    NitroPort_EncodeText(expected, codes, NITRO_PORT_TEXT_MAX);
    int i = 0;
    while (codes[i] == text[i] && codes[i] != 0xFFFF) {
        ++i;
    }
    return codes[i] == text[i];
}

static void test_text(void) {
    unsigned short out[6];
    NitroPort_EncodeText("Az9\n~", out, 6);
    assert(out[0] == 0x12B && out[1] == 0x15E && out[2] == 0x12A && out[3] == 0xE000);
    assert(out[4] == 0x1AC && out[5] == 0xFFFF);
    NitroPort_EncodeText("abc", out, 3);
    assert(out[1] == 0x146 && out[2] == 0xFFFF);
    NitroPort_EncodeText("abc", out, 1);
    assert(out[0] == 0xFFFF);
}

static void test_repel_prompt(void) {
    const int on = kj_cheats_find_switch("repel_prompt");
    unsigned short text[NITRO_PORT_TEXT_MAX];

    game_repels[0] = 1;
    game_repels[2] = 2;
    assert(NitroPort_RepelToOffer() == 0); /* the switch is off */
    kj_cheats_set_switch(on, true);
    assert(NitroPort_RepelToOffer() == 79); /* nothing used yet: the weakest */
    NitroPort_NoteRepelUsed(76);
    assert(NitroPort_RepelToOffer() == 76);
    NitroPort_RepelPromptText(76, text);
    assert(text_is(text, "The Repel's effect wore off.\nUse another?"));
    game_repels[0] = 0;
    assert(NitroPort_RepelToOffer() == 79);
    NitroPort_RepelPromptText(79, text);
    assert(text_is(text, "The Repel's effect wore off.\nUse a Repel?"));
    game_repels[2] = 0;
    assert(NitroPort_RepelToOffer() == 0);
    kj_cheats_set_switch(on, false);
}

static void test_use_another_text(void) {
    unsigned short name[NITRO_PORT_TEXT_MAX * 2], text[NITRO_PORT_TEXT_MAX];

    NitroPort_EncodeText("Rare Candy", name, NITRO_PORT_TEXT_MAX);
    NitroPort_UseAnotherText(name, text);
    assert(text_is(text, "Use another Rare Candy?"));
    for (int i = 0; i < NITRO_PORT_TEXT_MAX * 2 - 1; ++i) {
        name[i] = name[0];
    }
    name[NITRO_PORT_TEXT_MAX * 2 - 1] = 0xFFFF;
    NitroPort_UseAnotherText(name, text); /* cut, and still ended */
    assert(text[NITRO_PORT_TEXT_MAX - 1] == 0xFFFF && text[NITRO_PORT_TEXT_MAX - 2] != 0xFFFF);
}

/* Records are changed in place, asked about once, and forgotten on a restart. */
static void test_kept_answers(void) {
    unsigned char mon[44] = {45, 49, 49, 45, 65, 65, 12, 3, 45}, moves[471][16] = {{0}};
    unsigned short list[] = {1 << 9 | 33, 7 << 9 | 73, 0xFFFF};

    open_scripts();
    assert(run("data",
               "local n = 0\n"
               "on.species_data(function(e) n = n + 1; e.speed = 100 + n; e.ability1 = 65;"
               " if e.species == 386 and e.form == 2 then e.hp = 77 end end)\n"
               "on.move_data(function(e) if e.move == 33 then e.power = 40; e.kind = 1 end end)\n"
               "on.learn_move(function(e) e.level = e.level + 1; if e.move == 73 then e.move = 467 "
               "end end)\n"
               "on.hour(function(e) e.hour = (e.hour + 12) % 24 end)\n",
               ""));
    NitroPort_EditSpecies(1, mon);
    assert(mon[3] == 101 && mon[0x16] == 65 && mon[0] == 45 && mon[8] == 45);
    mon[3] = 45;
    NitroPort_EditSpecies(1, mon);
    assert(mon[3] == 101);
    mon[3] = 45;
    NitroPort_EditSpecies(494, mon); /* an Egg */
    NitroPort_EditSpecies(0, mon);
    NitroPort_EditSpecies(9999, mon);
    assert(mon[3] == 45);
    NitroPort_EditSpecies(497, mon); /* Deoxys' second other form */
    assert(mon[0] == 77);

    NitroPort_EditMoves(moves, 471);
    assert(moves[33][3] == 40 && moves[33][2] == 1 && moves[34][3] == 0);
    NitroPort_EditLearnset(1, 0, list);
    assert(list[0] == (2 << 9 | 33) && list[1] == (8 << 9 | 467) && list[2] == 0xFFFF);
    assert(NitroPort_AskHour(3) == 15 && NitroPort_AskHour(3) == 15 && NitroPort_AskHour(20) == 8);

    NitroPort_CheatPause(1);
    mon[3] = 45;
    NitroPort_EditSpecies(1, mon);
    assert(mon[3] == 45);
    NitroPort_CheatPause(0);
    kj_scripts_close();
    NitroPort_CheatForget();
    NitroPort_EditSpecies(1, mon);
    assert(mon[3] == 45 && NitroPort_AskHour(3) == 3);
}

static int chart_factor(const unsigned char (*chart)[3], int attack, int defend, bool *late) {
    *late = false;
    for (int i = 0; chart[i][0] != 0xFF; ++i) {
        *late |= chart[i][0] == 0xFE;
        if (chart[i][0] == attack && chart[i][1] == defend) {
            return chart[i][2];
        }
    }
    return 10;
}

static void test_type_chart(void) {
    static const unsigned char game[][3] = {
        {0, 5, 5}, {10, 12, 20}, {4, 2, 0}, {0xFE, 0xFE, 0}, {0, 7, 0}, {1, 7, 0}, {0xFF, 0xFF, 0}};
    bool late;

    open_scripts();
    assert(NitroPort_AskTypeChart(game) == game);
    assert(run("same", "on.type_matchup(function(e) end)", ""));
    assert(NitroPort_AskTypeChart(game) == game);
    assert(run("ice",
               "on.type_matchup(function(e) if e.attack == element.ICE and e.defend =="
               " element.WATER then e.percent = 180 end end)",
               ""));
    const unsigned char(*chart)[3] = NitroPort_AskTypeChart(game);
    assert(chart != game);
    assert(chart_factor(chart, 15, 11, &late) == 20 && !late);
    assert(chart_factor(chart, 10, 12, &late) == 20 && !late);
    assert(chart_factor(chart, 4, 2, &late) == 0 && !late);
    assert(chart_factor(chart, 0, 7, &late) == 0 && late);
    assert(chart_factor(chart, 3, 3, &late) == 10);
    assert(run("inverse",
               "on.type_matchup(function(e) e.percent = e.percent > 100 and 50 or 200 end)", ""));
    chart = NitroPort_AskTypeChart(game); /* the longest chart there can be */
    assert(chart_factor(chart, 0, 7, &late) == 20 && !late);
    assert(chart_factor(chart, 17, 17, &late) == 20);
    kj_scripts_close();
}

static void test_new_pokemon(void) {
    NitroPortNewMon mon = {.origin = NITRO_PORT_ORIGIN_WILD,
                           .species = 25,
                           .level = 5,
                           .trainer_id = 0x12345678,
                           .personality = 0xCAFE1234,
                           .gender_ratio = 127};
    int moves[4] = {33, 45, 0, 0}, item = 0;

    open_scripts();
    assert(!NitroPort_AskPokemonMade(&mon));
    assert(run("made",
               "on.pokemon_made(function(e) e.iv_speed = 31; e.nature = nature.TIMID;"
               " e.shiny = true end)\n"
               "on.moveset(function(e) e.move1 = 0; e.move2 = 85; e.move3 = 85;"
               " e.move4 = 98; e.item = item.LIGHT_BALL end)",
               ""));
    assert(NitroPort_AskPokemonMade(&mon));
    assert(mon.iv[3] == 31 && mon.iv[0] == 0);
    assert(mon.personality % 25 == 10 && shiny(mon.trainer_id, mon.personality));
    assert(((mon.personality & 0xFF) < 127) == ((0xCAFE1234u & 0xFF) < 127));
    assert(NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item));
    assert(moves[0] == 85 && moves[1] == 98 && moves[2] == 0 && moves[3] == 0 && item != 0);
    assert(run("none",
               "on.moveset(function(e) e.move1, e.move2, e.move3, e.move4 = 0, 0, 0, 0 end)", ""));
    NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item);
    assert(moves[0] == 85); /* nobody goes without a move */
    kj_scripts_close();
}

/* What a script asks for waits for the game to take it, once. */
static void test_requests(void) {
    open_scripts();
    assert(run("ask",
               "on.step(function() save_game(); assert(bag.use(item.POTION));"
               " assert(not bag.use(item.BICYCLE)) end)\n"
               "on.exp(function() save_game() end)\n",
               ""));
    assert(!NitroPort_TakeSaveRequest() && NitroPort_TakeItemRequest() == 0);
    NitroPort_TellStep(1, 2, 3);
    assert(NitroPort_TakeSaveRequest() && !NitroPort_TakeSaveRequest());
    assert(NitroPort_TakeItemRequest() == 17 && NitroPort_TakeItemRequest() == 0);
    NitroPort_AskExp(0, 5, 1, 10, 10); /* not in a battle */
    assert(game_logged("ask is off") && !NitroPort_TakeSaveRequest());
    kj_scripts_close();
}

static bool page_is(const NitroPortBattleFacts *facts, int page, const char *text) {
    unsigned short got[96];
    return NitroPort_BattleInfoPage(facts, page, got, 96) && text_is(got, text);
}

static void test_battle_info(void) {
    unsigned short out[96];
    NitroPortBattleFacts facts = {
        .battlers = {{.side = NITRO_PORT_SIDE_PLAYER}, {.side = NITRO_PORT_SIDE_FOE}},
        .battler_count = 2};

    assert(page_is(&facts, 0, "You:  no stat changes"));
    assert(page_is(&facts, 1, "Foe:  no stat changes"));
    assert(!NitroPort_BattleInfoPage(&facts, 2, out, 96));
    for (int i = 0; i < NITRO_PORT_STAGES; ++i) {
        facts.battlers[0].stages[i] = i % 2 != 0 ? -6 : 6;
    }
    assert(page_is(&facts, 0, "You:  Atk +6  Def -6  Spe +6\nSpA -6  SpD +6  Acc -6  Eva +6"));
    facts.weather = NITRO_PORT_BATTLE_RAIN;
    facts.weather_turns = 3;
    facts.trick_room = 5;
    facts.sides[1].spikes = 3;
    facts.sides[1].stealth_rock = 1;
    assert(page_is(&facts, 2, "Rain 3  Trick Room 5"));
    assert(page_is(&facts, 3, "Foe's side:  Spikes x 3\nStealth Rock"));
    assert(!NitroPort_BattleInfoPage(&facts, 4, out, 96));
    facts.weather_turns = 0;
    assert(page_is(&facts, 2, "Rain  Trick Room 5"));
}

static void test_text_back(void) {
    static const char k_all[] = "Az09 !?,./'()+-*#=&:;%_";
    static const unsigned short k_accents[] = {0x188, 0x170, 0x17F, 0x0E10, 0xFFFF};
    unsigned short codes[40];
    char back[40];
    NitroPort_EncodeText(k_all, codes, 40);
    NitroPort_DecodeText(codes, back, 40);
    assert(strcmp(back, k_all) == 0);
    NitroPort_DecodeText(codes, back, 3);
    assert(strcmp(back, "Az") == 0);
    NitroPort_DecodeText(k_accents, back, 40);
    assert(strcmp(back, "eNa?") == 0);
}

int main(int argc, char **argv) {
    assert(argc > 0);
    const char *const shipped = argc > 1 ? argv[1] : "cheats"; /* from the root */
    test_text();
    test_repel_prompt();
    test_use_another_text();
    test_requests();
    test_battle_info();
    test_text_back();
    test_kept_answers();
    test_type_chart();
    test_new_pokemon();
    test_list();
    test_events();
    test_personality();
    test_helpers();
    test_settings();
    test_item_range();
    test_bad_handlers();
    test_bad_scripts();
    test_many_events();
    test_files(argv[0]);
    test_switch_changes(argv[0]);
    test_battle_and_field_helpers();
    test_keeping();
    test_state_file(argv[0]);
    test_lookups();
    test_nuzlocke(shipped);
    game_party[0] = (NitroPortCheatMon){.personality = 1, .species = 25, .level = 5, .hp = 1};
    game_party_count = 2;
    game_party[1] = game_party[0];
    game_balls = 1;
    test_shipped(shipped);
    test_guides(shipped);
    test_shipped_list(shipped);
    test_random_species(shipped);
    puts("cheats: all tests passed");
    return 0;
}
