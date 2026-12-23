/* Native tests for cheats.txt, the switches and the script sandbox. */
#include "app/cheats.h"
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

/* ---------------------------------------------------------- a pretend game */

static NitroPortCheatMon s_party[6];
static int s_party_count;
static int s_balls;
static int s_badges;

int NitroPort_GamePartyCount(void) {
    return s_party_count;
}

int NitroPort_GamePartyMon(int slot, NitroPortCheatMon *mon) {
    assert(slot >= 0 && slot < s_party_count);
    *mon = s_party[slot];
    return 1;
}

int NitroPort_GameBoxMon(int slot) {
    assert(slot >= 0 && slot < s_party_count);
    if (!NitroPort_CheatInWarp() || s_party_count == 1) {
        return 0;
    }
    --s_party_count;
    memmove(&s_party[slot], &s_party[slot + 1],
            (size_t)(s_party_count - slot) * sizeof(s_party[0]));
    return 1;
}

int NitroPort_GameItemCount(int item) {
    return item == 17 ? 3 : 0;
}

int NitroPort_GameHasBall(void) {
    return s_balls;
}

int NitroPort_GameBadges(void) {
    return s_badges;
}

int NitroPort_GameFirstStage(int species) {
    return species == 404 || species == 405 ? 403 : species;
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
    assert(logged("talk: area 9 true nil"));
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
        assert(logged(told[i]));
    }
    assert(!logged("all is off") && !logged("a mistake in the port"));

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
    assert(logged("battle_start") && logged("turn_start") && logged("rules: step"));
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
    assert(!logged("is off"));
    kj_scripts_close();
}

/* ----------------------------------------------------- what scripts keep */

static const char COUNTER[] =
    "save.n = 0 save.name = 'new'\n"
    "on.repel_end(function() save.n = save.n + 1 save.name = nil save.deep = {[-5] = {1.5, true}} "
    "end)\n"
    "on.blackout(function() log('n', save.n, save.name, save.deep and save.deep[-5][1]) end)\n";

static bool counts(const char *text) {
    s_log[0] = '\0';
    NitroPort_TellBlackout();
    return logged(text) && !logged("is off");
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
        assert(kj_scripts_keep(bytes, sizeof(bytes)) > 0 && logged("bad is off"));
        assert(!logged("good is off"));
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
    s_party[0] = (NitroPortCheatMon){.personality = 0xFFFFFFFFu, .species = 403, .level = 9};
    s_party_count = 1;
    s_badges = 3;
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
    assert(logged("all good") && !logged("is off"));
    static const char *const bad[] = {"party[1] = 1", "bag.x = 1",        "party.to_box(2)",
                                      "bag.count(0)", "first_stage(494)", "party.heal()"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        char source[200];
        snprintf(source, sizeof(source), "on.blackout(function() %s end)", bad[i]);
        open_scripts();
        assert(run("bad", source, ""));
        NitroPort_TellBlackout();
        assert(logged("bad is off"));
    }
    open_scripts();
    assert(!run("early", "local n = #party", "") && !run("early", "badges()", ""));
    kj_scripts_close();
    s_party_count = 0;
    s_badges = 0;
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
    s_party[0] = (NitroPortCheatMon){.personality = 11, .species = 25, .level = 9, .hp = 9};
    s_party[1] = (NitroPortCheatMon){.personality = 22, .species = 404, .level = 9, .hp = 9};
    s_party_count = 2;
    s_balls = 0;
    open_scripts();
    assert(run("nuzlocke", source, ""));

    /* Nothing counts before the first ball. */
    NitroPort_TellWildBattle(7, 16, 3, 0, 1);
    NitroPort_TellFainted(NITRO_PORT_SIDE_PLAYER, 0, 25);
    NitroPort_TellBattleEnd(1, 1);
    NitroPort_TellMapEnter(1, 7, 1);
    assert(s_party_count == 2);

    s_balls = 1;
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
    assert(s_party_count == 2);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(s_party_count == 1 && s_party[0].personality == 22);
    NitroPort_TellFainted(NITRO_PORT_SIDE_PLAYER, 0, 404);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(s_party_count == 1);

    /* A reset takes back the deaths, and not what was saved. */
    s_party[1] = (NitroPortCheatMon){.personality = 11, .species = 25, .level = 9, .hp = 9};
    s_party_count = 2;
    kj_scripts_restore(bytes, length);
    NitroPort_TellMapEnter(2, 8, 1);
    assert(s_party_count == 2);
    NitroPort_TellWildBattle(7, 19, 3, 0, 1);
    assert(NitroPort_AskBallRefused(4, 19, 0) == 1);
    s_party[1].hp = 0; /* poison */
    NitroPort_TellStep(1, 1, 1);
    s_party[1].hp = 9;
    NitroPort_TellMapEnter(2, 8, 1);
    assert(s_party_count == 1 && !logged("is off"));
    kj_scripts_close();
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        kj_cheats_set_switch(i, false);
    }
    s_party_count = 0;
    s_balls = 0;
}

/* The cheats people get: each must load in every game, and survive each event. */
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
            s_log[0] = '\0';
            assert(kj_scripts_open(&config));
            assert(run(name, source, ""));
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
                NitroPort_TellFainted(i & 1, 0, species);
                NitroPort_TellMapEnter(3, 9, i & 1);
                NitroPort_TellBlackout();
                NitroPort_TellBattleEnd(1, 1);
            }
            if (logged("is off")) {
                puts(s_log);
            }
            assert(!logged("is off"));
            kj_scripts_close();
        }
        char listed[80];
        static char text[4096 + 1];
        snprintf(listed, sizeof(listed), "\n%s = off\n", name);
        assert(read_text(folder, "cheats", ".txt", text, sizeof(text)) > 0);
        assert(strstr(text, listed) != NULL);
        ++count;
    }
    assert(closedir(directory) == 0);
    assert(count > 0);
}

/* The list people copy must fit, name real cheats, and work with all of them on. */
static void test_shipped_list(const char *folder) {
    static char text[4096 + 1], source[8192];
    kj_cheats_list list;
    const size_t length = read_text(folder, "cheats", ".txt", text, sizeof(text));
    assert(length > 0);
    kj_cheats_parse(text, length, &list);
    assert(list.rejected == 0 && list.count > 0);
    open_scripts();
    for (int i = 0; i < list.count; ++i) {
        assert(!list.cheats[i].on);
        if (kj_cheats_find_switch(list.cheats[i].name) < 0) {
            assert(read_text(folder, list.cheats[i].name, ".lua", source, sizeof(source)) > 0);
            assert(run(list.cheats[i].name, source, text));
        }
    }
    NitroPort_AskPrizeMoney(1, 100);
    NitroPort_AskShopPrice(17, 300);
    assert(!logged("is off"));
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

int main(int argc, char **argv) {
    assert(argc > 0);
    const char *const shipped = argc > 1 ? argv[1] : "cheats"; /* from the root */
    test_list();
    test_events();
    test_personality();
    test_helpers();
    test_settings();
    test_bad_handlers();
    test_bad_scripts();
    test_many_events();
    test_files(argv[0]);
    test_battle_and_field_helpers();
    test_keeping();
    test_state_file(argv[0]);
    test_lookups();
    test_nuzlocke(shipped);
    s_party[0] = (NitroPortCheatMon){.personality = 1, .species = 25, .level = 5, .hp = 1};
    s_party_count = 2;
    s_party[1] = s_party[0];
    s_balls = 1;
    test_shipped(shipped);
    test_shipped_list(shipped);
    test_random_species(shipped);
    puts("cheats: all tests passed");
    return 0;
}
