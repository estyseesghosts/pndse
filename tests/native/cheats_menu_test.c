/* Native tests for the port's menu, changing cheats.txt, and personalities. */
#include "app/cheats.h"
#include "cheats/scripts.h"
#include "cheats_game.h"
#include "compat/nitro/include/nitro_port_menu.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ----------------------------------------------- the pretend game's answers */

static NitroPortMonDetails s_mon;
static int s_forgot = -1, s_boxes = 1, s_eggs;

static int s_backups, s_put_back = -1;
static const int k_items[] = {450, 447, 0};

int NitroPort_GameUsableItem(int index) {
    return k_items[index];
}

int NitroPort_BackupMake(void) {
    return s_backups < 2 ? ++s_backups : 0;
}

int NitroPort_BackupCount(void) {
    return s_backups;
}

void NitroPort_BackupName(int index, char *out, int size) {
    snprintf(out, (size_t)size, "2026-12-2%d 19:15", index);
}

int NitroPort_BackupIsAutomatic(int index) {
    return index == 1;
}

int NitroPort_BackupPutBack(int index) {
    s_put_back = index;
    return index == 0;
}

int NitroPort_GameMonDetails(int slot, NitroPortMonDetails *out) {
    if (slot == 1 && s_eggs) {
        return 0;
    }
    *out = s_mon;
    return 1;
}

void NitroPort_GameSetMonNature(int slot, int nature, int which) {
    assert(slot == 0);
    s_mon.nature = nature;
    s_mon.ability = s_mon.abilities[which];
}

void NitroPort_GameMonMoveName(int slot, int move, unsigned short *out, int size) {
    (void)slot;
    NitroPort_EncodeText(move == 2 ? "Cut" : "?", out, size);
}

void NitroPort_GameForgetMove(int slot, int move) {
    assert(slot == 0);
    s_forgot = move;
}

int NitroPort_GameBoxesAllowed(void) {
    return s_boxes;
}

/* ------------------------------------------------------------- personalities */

static uint32_t next_random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state ^ (*state >> 15);
}

static bool shiny(uint32_t id, uint32_t personality) {
    const uint32_t x = id ^ personality;
    return ((x >> 16) ^ (x & 0xFFFF)) < 8;
}

static void test_find_personality(void) {
    static const int k_ratios[] = {0, 31, 127, 191, 254, 255};
    uint32_t state = 1;

    for (int i = 0; i < 60000; ++i) {
        const uint32_t id = next_random(&state);
        uint32_t old = next_random(&state);
        const int ratio = k_ratios[i % 6];
        const int nature = i % 25;
        const int ability = (i / 25) & 1;
        if (i % 3 == 0) { /* make it a shiny one */
            const uint32_t low = old & 0xFFFF;
            old = (((id >> 16) ^ (id & 0xFFFF) ^ low ^ (i & 7u)) << 16) | low;
            assert(shiny(id, old));
        }
        const bool shiny_wanted = i % 7 == 0 ? !shiny(id, old) : shiny(id, old);
        const uint32_t new =
            NitroPort_FindPersonality(id, old, shiny_wanted, ratio, nature, ability);
        assert(new % 25 == (uint32_t)nature && (new & 1) == (uint32_t)ability);
        assert(shiny(id, new) == shiny_wanted);
        assert(NitroPort_IsShiny(id, new) == shiny_wanted);
        if (ratio > 0 && ratio < 254) {
            assert(((new & 0xFF) < (uint32_t)ratio) == ((old & 0xFF) < (uint32_t)ratio));
        }
    }
}

/* What a Pokemon is before the games scramble it. */
static uint16_t block_word(const uint8_t *plain, int places_index, int block, int word) {
    static const uint8_t k_orders[4][4] = {{0, 1, 2, 3}, {1, 2, 3, 0}, {3, 2, 1, 0}, {0, 1, 3, 2}};
    uint16_t value;
    memcpy(&value, plain + k_orders[places_index][block] * 32 + word * 2, 2);
    return value;
}

static void lay_over(uint8_t *bytes, size_t size, uint32_t seed) {
    for (size_t i = 0; i < size; i += 2) {
        uint16_t word;
        seed = seed * 1103515245u + 24691u;
        memcpy(&word, bytes + i, 2);
        word ^= (uint16_t)(seed >> 16);
        memcpy(bytes + i, &word, 2);
    }
}

static void test_change_personality(void) {
    /* These choose the orders 0, 18, 23 and 25 of the games' table. */
    static const uint32_t k_personalities[4] = {0u << 13, 18u << 13 | 5, 23u << 13 | 9,
                                                25u << 13 | 0xF0000000u};
    uint8_t mon[236] = {0}, party[100];
    uint16_t sum = 0;

    for (int block = 0; block < 4; ++block) {
        for (int word = 0; word < 16; ++word) {
            const uint16_t value = (uint16_t)(block * 1000 + word * 7);
            memcpy(mon + 8 + block * 32 + word * 2, &value, 2);
            sum = (uint16_t)(sum + value);
        }
    }
    for (int i = 0; i < 100; ++i) {
        party[i] = (uint8_t)(i * 3);
    }
    memcpy(mon + 136, party, sizeof(party));
    memcpy(mon + 6, &sum, 2);
    lay_over(mon + 8, 128, sum);
    lay_over(mon + 136, 100, 0);

    for (int i = 1; i <= 4; ++i) {
        const uint32_t personality = k_personalities[i % 4];
        uint8_t plain[236];
        uint32_t stored;
        NitroPort_ChangePersonality(mon, personality);
        memcpy(&stored, mon, 4);
        assert(stored == personality);
        memcpy(plain, mon, sizeof(plain));
        lay_over(plain + 8, 128, sum);
        lay_over(plain + 136, 100, personality);
        assert(memcmp(plain + 136, party, sizeof(party)) == 0);
        for (int block = 0; block < 4; ++block) {
            for (int word = 0; word < 16; ++word) {
                assert(block_word(plain + 8, i % 4, block, word) == block * 1000 + word * 7);
            }
        }
    }

    /* While the games have it open, nothing is laid over the data. */
    uint8_t open[236] = {0}, was[236];
    open[4] = 3;
    open[8] = 77;
    open[136] = 5;
    memcpy(was, open, sizeof(was));
    NitroPort_ChangePersonality(open, 25u << 13); /* swaps the last two blocks only */
    assert(open[8] == 77 && open[136] == 5);
    NitroPort_ChangePersonality(open, 0);
    assert(memcmp(open, was, sizeof(was)) == 0);
}

/* -------------------------------------------------------------- cheats.txt */

static void check_edit(const char *text, const char *name, bool on, const char *expected) {
    size_t length = 0;
    char *out = kj_cheats_edit(text, strlen(text), name, on, &length);
    assert(out != NULL && length == strlen(expected) && memcmp(out, expected, length) == 0);
    free(out);
}

static void test_edit(void) {
    check_edit("", "menu", true, "menu = on\n");
    check_edit("# a\r\nMenu = OFF # why\r\nx = on", "menu", true,
               "# a\r\nMenu = on # why\r\nx = on");
    check_edit("a = on\na = off\n", "a", true, "a = on\na = on\n");
    check_edit("cap.limit = 9", "cap", true, "cap.limit = 9\ncap = on\n");
    check_edit("cap = maybe\n", "cap", false, "cap = maybe\ncap = off\n");
    check_edit("ab = on\n", "a", false, "ab = on\na = off\n");
}

/* ---------------------------------------------------------------- the menu */

static bool text_is(const unsigned short *codes, const char *text) {
    unsigned short expected[NITRO_PORT_MENU_TEXT];
    NitroPort_EncodeText(text, expected, NITRO_PORT_MENU_TEXT);
    size_t n = 0;
    while (codes[n] == expected[n] && codes[n] != 0xFFFF) {
        ++n;
    }
    return codes[n] == expected[n];
}

static bool row_is(int row, const char *left, const char *right, bool selected) {
    NitroPortMenuRow got;
    return NitroPort_MenuRow(row, &got) && text_is(got.left, left) && text_is(got.right, right) &&
           (got.selected != 0) == selected;
}

static bool title_is(const char *text) {
    unsigned short title[NITRO_PORT_MENU_TEXT];
    NitroPort_MenuTitle(title);
    return text_is(title, text);
}

static int press(int key, int times) {
    int answer = NITRO_PORT_MENU_STAY;
    while (times-- > 0) {
        answer = NitroPort_MenuPress(key);
    }
    return answer;
}

#define UP NITRO_PORT_MENU_KEY_UP
#define DOWN NITRO_PORT_MENU_KEY_DOWN
#define LEFT NITRO_PORT_MENU_KEY_LEFT
#define RIGHT NITRO_PORT_MENU_KEY_RIGHT
#define A NITRO_PORT_MENU_KEY_A
#define B NITRO_PORT_MENU_KEY_B

static void write_file(const char *folder, const char *name, const char *text) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    FILE *file = fopen(path, "wb");
    assert(file != NULL && fputs(text, file) >= 0 && fclose(file) == 0);
}

static bool file_is(const char *folder, const char *name, const char *text) {
    char path[600], got[1024];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    got[fread(got, 1, sizeof(got) - 1, file)] = '\0';
    fclose(file);
    return strcmp(got, text) == 0;
}

static void test_cheats_page(const char *program) {
    char folder[512], path[600];
    snprintf(folder, sizeof(folder), "%s.d", program);
    assert(mkdir(folder, 0700) == 0);

    assert(!NitroPort_MenuOpen()); /* not turned on */
    write_file(folder, "cheats.txt", "menu = on\ncount = on\nset_mode = off\n");
    write_file(folder, "count.lua",
               "save.n = 0\non.gift(function(e) save.n = save.n + 1; e.level = save.n end)\n");
    write_file(folder, "extra.lua", "on.gift(function(e) e.species = 7 end)\n");
    write_file(folder, "notes.txt", "");
    kj_cheats_load(folder, "heartgold", 1);
    int gift[] = {25, 5, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3);
    assert(gift[0] == 25 && gift[1] == 1);

    /* The menu itself is not in the list, and notes.txt is no cheat. */
    assert(NitroPort_MenuOpen());
    assert(title_is("Menu") && row_is(0, "Cheats", "", true) && row_is(1, "Pokemon", "", false));
    assert(press(A, 1) == NITRO_PORT_MENU_REDRAW);
    assert(title_is("Cheats") && row_is(0, "Count", "On", true) &&
           row_is(1, "Set Mode", "Off", false));
    assert(row_is(6, "Walk Through Walls", "Off", false));
    assert(press(UP, 1) == NITRO_PORT_MENU_REDRAW); /* around to the last */
    assert(row_is(6, "Extra", "Off", true));
    press(A, 1);
    assert(row_is(6, "Extra", "On", true));
    press(LEFT, 5);
    assert(row_is(0, "Count", "On", true) && press(LEFT, 1) == NITRO_PORT_MENU_STAY);
    press(DOWN, 1);
    press(A, 1);
    assert(press(B, 1) == NITRO_PORT_MENU_REDRAW && press(B, 1) == NITRO_PORT_MENU_CLOSE);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE)); /* only once it closes */
    NitroPort_MenuClose();
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_SET_MODE));
    assert(file_is(folder, "cheats.txt", "menu = on\ncount = on\nset_mode = on\nextra = on\n"));

    /* `count` went on counting, and `extra` runs. */
    NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3);
    assert(gift[0] == 7 && gift[1] == 2);

    /* Nothing changed, nothing is written. */
    write_file(folder, "cheats.txt", "menu = on\n");
    assert(NitroPort_MenuOpen());
    press(A, 2);
    press(A, 1);
    NitroPort_MenuClose();
    assert(file_is(folder, "cheats.txt", "menu = on\n"));

    static const char *const k_files[] = {"cheats.txt", "count.lua", "extra.lua", "notes.txt",
                                          "heartgold.dat"};
    for (size_t i = 0; i < sizeof(k_files) / sizeof(k_files[0]); ++i) {
        snprintf(path, sizeof(path), "%s/%s", folder, k_files[i]);
        remove(path);
    }
    assert(rmdir(folder) == 0);
}

/* ------------------------------------------------------------ the settings */

static bool shows(const kj_setting *setting, const char *text) {
    char got[KJ_SETTING_VALUE];
    kj_setting_text(setting, got);
    return strcmp(got, text) == 0;
}

static void test_settings(void) {
    static const char k_source[] = "-- Words = that; mean; nothing\r\n"
                                   "--@ group = Challenge\r\n"
                                   "--@ limit = 50; 1 to 100 by 10; Level\r\n"
                                   "--@ sky = clear; clear, rain,snow; The sky\n"
                                   "--@ first = 133; species; First\n"
                                   "--@ more = off; on or off; More\n"
                                   "--@ bad = 5; 9 to 1; Backwards\n"
                                   "--@ bad = 5; 6 to 9; Usual value outside\n"
                                   "--@ bad = 5; 1 to 9 by 2 x; Words after\n"
                                   "--@ bad = 5; 1 to 9\n"
                                   "--@ bad = 5; 1 to 9; a label with more letters than fit\n"
                                   "--@ bad = -5; 1 to 9; Negative\n"
                                   "--@\n"
                                   "local x = 1\n"
                                   "--@ late = 1; 1 to 9; After the code\n";
    static const char k_list[] = "cap.limit = 7\nCap.limit = 25 # mine\ncap.sky = Fog\n"
                                 "caps.more = on\ncap.first = 700\n";
    kj_setting got[KJ_SETTINGS_MAX];

    const int count =
        kj_settings_read("cap", k_source, sizeof(k_source) - 1, k_list, sizeof(k_list) - 1, got);
    assert(count == 4);
    assert(strcmp(got[0].name, "limit") == 0 && strcmp(got[0].label, "Level") == 0);
    assert(shows(&got[0], "25") && shows(&got[1], "Fog") && shows(&got[3], "off"));

    /* Steps land on round numbers and stop at the ends. */
    kj_setting_step(&got[0], 1);
    assert(shows(&got[0], "30"));
    got[0].value = 25;
    kj_setting_step(&got[0], -1);
    assert(shows(&got[0], "20"));
    for (int i = 0; i < 9; ++i) {
        kj_setting_step(&got[0], -1);
    }
    assert(shows(&got[0], "1"));
    kj_setting_step(&got[0], 1);
    assert(shows(&got[0], "10"));

    /* A word that is not in the list stays until it changes. */
    kj_setting_step(&got[1], -1);
    assert(shows(&got[1], "snow"));
    kj_setting_step(&got[1], 1);
    assert(shows(&got[1], "clear") && kj_setting_digits(&got[1]) == 0);

    assert(shows(&got[2], "700") && kj_setting_digits(&got[2]) == 3);
    kj_setting_turn_digit(&got[2], 0, 0);
    assert(shows(&got[2], "493"));
    kj_setting_turn_digit(&got[2], 1, 1);
    assert(shows(&got[2], "403"));
    kj_setting_turn_digit(&got[2], 2, 1);
    assert(shows(&got[2], "493"));

    assert(kj_settings_read("cap", "", 0, "", 0, got) == 0);
    assert(kj_settings_read("cap", "--@ a = 1; 1 to 9; A", 20, "", 0, got) == 1);
}

static void test_settings_page(const char *program) {
    char folder[512], path[600];
    snprintf(folder, sizeof(folder), "%s.d", program);
    assert(mkdir(folder, 0700) == 0);
    write_file(folder, "cheats.txt", "menu = on\ncap = on\ncap.limit = 12 # mine\n");
    write_file(folder, "cap.lua",
               "--@ limit = 50; 1 to 100; Level\n--@ old_rod = off; on or off; Too\n"
               "--@ first = 133; species; First\n"
               "on.gift(function(e) e.level = option.limit end)\n");
    kj_cheats_load(folder, "heartgold", 1);
    assert(NitroPort_MenuOpen());
    press(A, 2);
    assert(title_is("Cap") && row_is(0, "Turned on", "Yes", true) &&
           row_is(1, "Level", "12", false) && row_is(2, "Too", "Off", false) &&
           row_is(3, "First", "Eevee", false));
    press(DOWN, 1);
    press(RIGHT, 1);
    assert(row_is(1, "Level", "13", true));
    press(A, 1);
    assert(title_is("A: Done  B: Undo") && row_is(1, "Level", "01(3)", true));
    press(LEFT, 1);
    press(UP, 2);
    assert(row_is(1, "Level", "0(3)3", true));
    press(B, 1);
    assert(title_is("Cap") && row_is(1, "Level", "13", true));
    press(A, 1);
    press(LEFT, 1);
    press(DOWN, 1);
    press(A, 1);
    assert(row_is(1, "Level", "3", true));
    press(DOWN, 1);
    press(A, 1);
    assert(row_is(2, "Too", "On", true));
    press(DOWN, 1);
    press(A, 1);
    assert(row_is(3, "Eevee", "13(3)", true));
    press(DOWN, 1);
    press(A, 1);
    press(B, 1);
    assert(title_is("Cheats"));
    bool plural = false;
    for (int i = 0; i < 40; ++i) {
        press(DOWN, 1);
        plural = plural || row_is(NITRO_PORT_MENU_ROWS - 1, "Forget HMs", "Off", true);
    }
    assert(plural);
    NitroPort_MenuClose();
    assert(file_is(folder, "cheats.txt",
                   "menu = on\ncap = on\ncap.limit = 3 # mine\ncap.old_rod = on\n"
                   "cap.first = 132\n"));
    int gift[] = {25, 5, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3);
    assert(gift[1] == 3); /* it counts at once */

    /* Closed without going back first. */
    assert(NitroPort_MenuOpen());
    press(A, 2);
    press(DOWN, 1);
    press(LEFT, 1);
    NitroPort_MenuClose();
    NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, gift, 3);
    assert(gift[1] == 2);

    static const char *const k_files[] = {"cheats.txt", "cap.lua", "heartgold.dat"};
    for (size_t i = 0; i < sizeof(k_files) / sizeof(k_files[0]); ++i) {
        snprintf(path, sizeof(path), "%s/%s", folder, k_files[i]);
        remove(path);
    }
    assert(rmdir(folder) == 0);
    kj_cheats_load(folder, "heartgold", 1);
}

static void test_items_and_saves(void) {
    kj_cheats_set_switch(kj_cheats_find_switch("menu"), true);
    assert(NitroPort_MenuOpen());
    press(DOWN, 2);
    assert(row_is(2, "Key Items", "", true) && row_is(4, "Save Backups", "", false));
    press(A, 1);
    assert(title_is("Key Items") && row_is(0, "Bicycle", "", true) && !row_is(2, "", "", false));
    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_USE_ITEM && NitroPort_MenuItem() == 447);
    press(B, 1);

    press(DOWN, 2);
    press(A, 1);
    assert(title_is("Save Backups") && row_is(0, "Back up now", "", true));
    press(A, 1);
    assert(row_is(0, "Back up now", "Done", true) && row_is(1, "2026-12-20 19:15", "", false));
    press(A, 1);
    assert(row_is(2, "2026-12-21 19:15", "Auto", false));
    press(A, 1);
    assert(row_is(0, "Back up now", "Not now", true));
    press(DOWN, 2);
    press(A, 1);
    assert(title_is("Back to this save?") && row_is(0, "Keep playing", "", true));
    press(A, 1);
    assert(title_is("Save Backups") && s_put_back == -1);
    press(DOWN, 2);
    press(A, 1);
    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_REDRAW && s_put_back == 1); /* it failed */
    press(DOWN, 1);
    press(A, 1);
    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_QUIT && s_put_back == 0);
    NitroPort_MenuClose();
}

static void test_script_pages(void) {
    static const char k_good[] =
        "save.n = 4\n"
        "page('Tracker', function() return { 'One', { area_name(12), save.n }, {} } end)\n";
    static const char k_long[] = "page('Long', function() local t = {}\n"
                                 "for i = 1, 200 do t[i] = { i } end return t end)\n"
                                 "page('Broken', function() return 5 end)\n";
    const kj_scripts_config config = {.game = "platinum", .seed = 7};

    kj_cheats_set_switch(kj_cheats_find_switch("menu"), true);
    assert(kj_scripts_open(&config));
    assert(kj_scripts_run("good", k_good, sizeof(k_good) - 1, "", 0));
    assert(kj_scripts_run("long", k_long, sizeof(k_long) - 1, "", 0));
    assert(!kj_scripts_run("bad", "page('Gone', function() end) error('no')", 40, "", 0));
    assert(kj_scripts_page_count() == 3);
    assert(NitroPort_MenuOpen());
    press(UP, 3);
    assert(row_is(5, "Long", "", false));
    press(A, 1);
    assert(title_is("Tracker") && row_is(0, "One", "", true) && row_is(1, "Area12", "4", false) &&
           row_is(2, "", "", false));
    press(B, 1);
    press(DOWN, 1);
    press(A, 1);
    assert(title_is("Long") && press(RIGHT, 30) == NITRO_PORT_MENU_STAY);
    assert(row_is(6, "100", "", true)); /* the most a page may have */
    press(B, 1);
    press(DOWN, 1);
    press(A, 1); /* fails, and takes its script's other page along */
    assert(title_is("Menu") && game_logged("long is off") && kj_scripts_page_count() == 1);
    press(UP, 1);
    press(A, 1);
    assert(title_is("Tracker"));
    NitroPort_MenuClose(); /* with a page open */
    kj_scripts_close();
    assert(kj_scripts_page_count() == 0);
}

static void test_mon_pages(void) {
    kj_cheats_set_switch(kj_cheats_find_switch("menu"), true);
    s_mon = (NitroPortMonDetails){.iv = {31, 0, 1, 2, 3, 4},
                                  .ev = {252},
                                  .nature = 3,
                                  .ability = 9,
                                  .abilities = {9, 31},
                                  .can_forget = 1};
    s_eggs = 1;
    game_party_count = 2;
    assert(NitroPort_MenuOpen());
    press(DOWN, 1);
    press(A, 1);
    assert(row_is(0, "Mon0", "", true) && row_is(1, "Mon1", "-", false));
    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_STAY); /* an Egg */
    press(UP, 1);
    press(A, 1);
    assert(title_is("Mon0") && row_is(1, "Relearn a Move", "None", false));
    assert(row_is(3, "Nature", "Adamant", false) && row_is(4, "Ability", "Static", false));
    assert(press(A, 1) == NITRO_PORT_MENU_RENAME && NitroPort_MenuSlot() == 0);
    NitroPort_MenuReturned(-1);
    assert(title_is("Mon0"));

    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_STAY);
    press(DOWN, 1);
    assert(press(A, 1) == NITRO_PORT_MENU_FORGET);
    NitroPort_MenuReturned(2);
    assert(title_is("Forget this move?") && row_is(0, "Keep it", "", true) &&
           row_is(1, "Forget", "Cut", false));
    press(A, 1);
    assert(s_forgot == -1);
    press(A, 1);
    NitroPort_MenuReturned(2);
    press(DOWN, 1);
    press(A, 1);
    assert(s_forgot == 2 && title_is("Mon0"));

    /* Nature and Ability change only with A. */
    press(DOWN, 1);
    press(RIGHT, 1);
    assert(row_is(3, "Nature", "Naughty", true) && s_mon.nature == 3);
    assert(title_is("A: Change  B: Undo"));
    press(B, 1);
    assert(row_is(3, "Nature", "Adamant", true));
    press(LEFT, 4);
    press(DOWN, 1);
    press(RIGHT, 1);
    press(A, 1);
    assert(s_mon.nature == 24 && s_mon.ability == 31 && title_is("Mon0"));
    s_mon.nature = 3;
    press(B, 1);
    press(A, 1);
    press(UP, 1);
    press(A, 1);
    assert(row_is(0, "HP", "IV 31  EV 252", true) && row_is(1, "Attack +", "IV 0  EV 0", false));
    assert(row_is(4, "Sp Attack -", "IV 3  EV 0", false));
    NitroPortMenuRow none;
    assert(!NitroPort_MenuRow(6, &none));
    press(B, 3);

    s_boxes = 0;
    press(DOWN, 2);
    assert(row_is(3, "PC Boxes", "Not here", true) && press(A, 1) == NITRO_PORT_MENU_STAY);
    s_boxes = 1;
    assert(press(A, 1) == NITRO_PORT_MENU_BOXES);
    NitroPort_MenuReturned(-1);
    assert(title_is("Menu"));
    NitroPort_MenuClose();
}

int main(int argc, char **argv) {
    assert(argc > 0);
    test_find_personality();
    test_change_personality();
    test_edit();
    test_cheats_page(argv[0]);
    test_settings();
    test_settings_page(argv[0]);
    test_mon_pages();
    test_items_and_saves();
    test_script_pages();
    puts("cheats menu: all tests passed");
    return 0;
}
