/* Ported and extended from unowa-pndse/tests/host/cheats_lua_test.c.
 *
 * The original exercised the Lua event dispatch, script loading, cheats.txt
 * editing and config reload. This version uses pndse's cheats/ folder and adds
 * the bounds and crash-safety regressions for the cheats path:
 *   - .new recovery when power goes between writing and replacing cheats.txt
 *   - a config larger than the old 8 KiB cap still saves and reloads
 *   - failed writes are reported instead of silently ignored
 *   - type-chart row/index bounds and the AskMoveset return contract
 */

#define _POSIX_C_SOURCE 200809L

#include "app/cheats.h"
#include "cheats/events.h"
#include "cheats/scripts.h"
#include "cheats_game.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "compat/nitro/include/nitro_port_menu.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Stubs for the game functions the menu asks about; this test only exercises
 * cheats.txt writes through MenuClose. */
int NitroPort_GameUsableItem(int index) {
    (void)index;
    return 0;
}
int NitroPort_GameBoxesAllowed(void) {
    return 0;
}
int NitroPort_GameMonDetails(int slot, NitroPortMonDetails *out) {
    (void)slot;
    (void)out;
    return 0;
}
void NitroPort_GameSetMonNature(int slot, int nature, int which) {
    (void)slot;
    (void)nature;
    (void)which;
}
void NitroPort_GameMonMoveName(int slot, int move, unsigned short *out, int size) {
    (void)slot;
    (void)move;
    NitroPort_EncodeText("?", out, size);
}
void NitroPort_GameForgetMove(int slot, int move) {
    (void)slot;
    (void)move;
}
int NitroPort_BackupMake(void) {
    return 0;
}
int NitroPort_BackupCount(void) {
    return 0;
}
void NitroPort_BackupName(int index, char *out, int size) {
    (void)index;
    snprintf(out, (size_t)size, "none");
}
int NitroPort_BackupIsAutomatic(int index) {
    (void)index;
    return 0;
}
int NitroPort_BackupPutBack(int index) {
    (void)index;
    return 0;
}

static void remove_tree(const char *path) {
    DIR *dir = opendir(path);
    if (dir != NULL) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            char child[512];
            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            struct stat info;
            if (lstat(child, &info) == 0 && S_ISDIR(info.st_mode)) {
                remove_tree(child);
            } else {
                unlink(child);
            }
        }
        closedir(dir);
    }
    rmdir(path);
}

static char *make_folder(void) {
    const char *base = getenv("TMPDIR");
    if (base == NULL) {
        base = getenv("HOME");
    }
    assert(base != NULL);
    char template[512];
    snprintf(template, sizeof(template), "%s/pndse-cheats-lua.XXXXXX", base);
    char *folder = mkdtemp(template);
    assert(folder != NULL);
    return strdup(folder);
}

static void write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    const size_t length = strlen(text);
    assert(fwrite(text, 1, length, file) == length);
    assert(fclose(file) == 0);
}

static char *read_text(const char *path) {
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    assert(fseek(file, 0, SEEK_END) == 0);
    const long size = ftell(file);
    assert(size >= 0);
    assert(fseek(file, 0, SEEK_SET) == 0);
    char *text = malloc((size_t)size + 1);
    assert(text != NULL);
    assert(fread(text, 1, (size_t)size, file) == (size_t)size);
    text[size] = '\0';
    fclose(file);
    return text;
}

static void copy_script(const char *folder, const char *name) {
    char source_path[256], dest_path[512], bytes[32768];
    snprintf(source_path, sizeof(source_path), "cheats/%s.lua", name);
    snprintf(dest_path, sizeof(dest_path), "%s/%s.lua", folder, name);
    FILE *source = fopen(source_path, "rb");
    assert(source != NULL);
    size_t length = fread(bytes, 1, sizeof(bytes), source);
    assert(feof(source) && !ferror(source));
    fclose(source);
    FILE *dest = fopen(dest_path, "wb");
    assert(dest != NULL);
    assert(fwrite(bytes, 1, length, dest) == length);
    assert(fclose(dest) == 0);
}

static bool run_source(const char *name, const char *source) {
    return kj_scripts_run(name, source, strlen(source), "", 0);
}

static void assert_config_line(const char *folder, const char *line) {
    char path[512];
    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    char *text = read_text(path);
    assert(strstr(text, line) != NULL);
    free(text);
}

/* Cases from unowa's cheats_lua_test.c, using pndse's own cheats/ folder. */
static void test_lua_and_config(const char *folder) {
    assert(NitroPort_AskEncounter(0, 50, 1) == 1);
    assert(NitroPort_AskEncounter(1, 50, 0) == 0);
    assert(NitroPort_AskRepel(0) == 0 && NitroPort_AskRepel(1) == 1);
    static const char invalid[] = "on.exp(function(e) e.amount = 10 end) error('bad script')";
    static const char valid[] = "on.exp(function(e) e.amount = 4321 end)";
    const kj_scripts_config config = {.game = "heartgold", .seed = 7};
    assert(kj_scripts_open(&config));

    assert(!run_source("broken", invalid));
    assert(!NitroPort_CheatListens(NITRO_PORT_EVENT_EXP));
    int values[] = {1, 50, 1, 0, 125};
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, values, 5) == 0);
    assert(values[4] == 125);

    assert(run_source("working", valid));
    assert(NitroPort_CheatListens(NITRO_PORT_EVENT_EXP));
    assert(NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, values, 5) != 0);
    assert(values[4] == 4321);
    kj_scripts_close();

    assert(kj_scripts_open(&config));
    int loaded = 0;
    DIR *scripts_dir = opendir("cheats");
    assert(scripts_dir != NULL);
    struct dirent *entry;
    while ((entry = readdir(scripts_dir)) != NULL) {
        const char *dot = strrchr(entry->d_name, '.');
        if (dot == NULL || strcmp(dot, ".lua") != 0) {
            continue;
        }
        char name[64], path[256];
        const size_t length = (size_t)(dot - entry->d_name);
        assert(length < sizeof(name));
        memcpy(name, entry->d_name, length);
        name[length] = '\0';
        snprintf(path, sizeof(path), "cheats/%s.lua", name);
        char source[4096];
        FILE *fp = fopen(path, "rb");
        assert(fp != NULL);
        const size_t len = fread(source, 1, sizeof(source), fp);
        assert(feof(fp) && !ferror(fp));
        fclose(fp);
        if (!kj_scripts_run(name, source, len, "", 0)) {
            fprintf(stderr, "%s: %s\n", name, game_log);
            assert(false);
        }
        ++loaded;
    }
    closedir(scripts_dir);
    assert(loaded > 40);
    kj_scripts_close();

    static const char original[] = "# Keep this note\n"
                                   "fast_text = off\n"
                                   "shop_sale.percent = 50\n";
    size_t length = 0;
    char *edited = kj_cheats_edit(original, sizeof(original) - 1, "fast_text", true, &length);
    assert(edited != NULL);
    assert(strstr(edited, "fast_text = on\n") != NULL);
    assert(strstr(edited, "# Keep this note\n") != NULL);
    assert(strstr(edited, "shop_sale.percent = 50\n") != NULL);
    free(edited);

    edited = kj_cheats_set_line(original, sizeof(original) - 1, "shop_sale.percent", "35", &length);
    assert(edited != NULL);
    assert(strstr(edited, "shop_sale.percent = 35\n") != NULL);
    free(edited);

    edited = kj_cheats_edit(original, sizeof(original) - 1, "skip_scenes", true, &length);
    assert(edited != NULL);
    assert(strstr(edited, "skip_scenes = on\n") != NULL);
    free(edited);

    copy_script(folder, "no_encounters");
    copy_script(folder, "infinite_repel");
    copy_script(folder, "shop_sale");
    copy_script(folder, "level_cap");
    char config_path[512];
    snprintf(config_path, sizeof(config_path), "%s/cheats.txt", folder);
    write_text(config_path, "# Keep this note\n"
                            "no_encounters = off\n"
                            "infinite_repel = off\n"
                            "shop_sale.percent = 70\n"
                            "level_cap.limit = 30\n");
    kj_cheats_load(folder, "heartgold", 11);
    assert(NitroPort_AskEncounter(0, 50, 1) == 1);
    assert(!NitroPort_AskRepel(0));

    kj_cheats_list list;
    assert(kj_cheats_list_all(&list));
    bool saw_menu = false, saw_script = false;
    for (int i = 0; i < list.count; ++i) {
        saw_menu |= strcmp(list.cheats[i].name, "menu") == 0;
        saw_script |= strcmp(list.cheats[i].name, "level_cap") == 0;
    }
    assert(saw_menu && saw_script);
    const int fast_forward = kj_cheats_find_switch("fast_forward");
    assert(fast_forward >= 0);
    assert(!NitroPort_Cheat((NitroPortCheat)fast_forward));
    kj_cheats_set_switch(fast_forward, true);
    assert(NitroPort_Cheat((NitroPortCheat)fast_forward));
    kj_cheats_set_switch(fast_forward, false);
    assert(!NitroPort_Cheat((NitroPortCheat)fast_forward));

    kj_setting settings[KJ_SETTINGS_MAX];
    const int count = kj_cheats_settings("shop_sale", settings);
    assert(count == 1 && strcmp(settings[0].name, "percent") == 0);
    settings[0].value = 35;
    assert(kj_cheats_write_settings("shop_sale", settings, count));
    assert_config_line(folder, "shop_sale.percent = 35");
    assert_config_line(folder, "# Keep this note");

    kj_cheats_list changes = {.count = 3};
    strcpy(changes.cheats[0].name, "no_encounters");
    changes.cheats[0].on = false;
    strcpy(changes.cheats[1].name, "infinite_repel");
    changes.cheats[1].on = true;
    strcpy(changes.cheats[2].name, "level_cap");
    changes.cheats[2].on = true;
    assert(kj_cheats_change(&changes));
    assert_config_line(folder, "no_encounters = off");
    assert_config_line(folder, "infinite_repel = on");
    assert_config_line(folder, "level_cap = on");
    assert_config_line(folder, "shop_sale.percent = 35");
    assert_config_line(folder, "# Keep this note");
    assert(NitroPort_AskEncounter(0, 50, 1) == 1);
    assert(NitroPort_AskRepel(0) == 1);
    assert(NitroPort_AskExp(0, 40, 1, 100, 100) == 0);

    write_text(config_path, "no_encounters = on\ninfinite_repel = off\n");
    kj_cheats_load(folder, "heartgold", 11);
    assert(!NitroPort_AskEncounter(0, 50, 1));
    assert(!NitroPort_AskRepel(0));
}

/* Power failing between writing cheats.txt.new and renaming it must not lose
 * the player's settings: state.c already has this recovery. */
static void test_new_recovery(const char *folder) {
    char config_path[512], new_path[512];
    snprintf(config_path, sizeof(config_path), "%s/cheats.txt", folder);
    snprintf(new_path, sizeof(new_path), "%s/cheats.txt.new", folder);
    write_text(new_path, "# recovered\nfast_text = on\n");
    unlink(config_path);

    kj_cheats_list list;
    assert(kj_cheats_list_all(&list));
    bool found = false;
    for (int i = 0; i < list.count; ++i) {
        if (strcmp(list.cheats[i].name, "fast_text") == 0) {
            found = list.cheats[i].on;
        }
    }
    assert(found);

    kj_cheats_load(folder, "heartgold", 11);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    kj_cheats_list changes = {.count = 1};
    strcpy(changes.cheats[0].name, "fast_text");
    changes.cheats[0].on = false;
    assert(kj_cheats_change(&changes));
    assert_config_line(folder, "fast_text = off");
    assert_config_line(folder, "# recovered");
}

/* A file past the 8 KiB read cap cannot be edited by appending lines. The
 * menu must rewrite it compactly instead of silently failing, keeping the
 * final value of every cheat and setting. */
static void test_large_config(const char *folder) {
    char config_path[512];
    snprintf(config_path, sizeof(config_path), "%s/cheats.txt", folder);
    const char *note = "# This comment keeps the file above the 8 KiB cap.\n"
                       "################################################################\n";
    FILE *file = fopen(config_path, "wb");
    assert(file != NULL);
    for (int i = 0; i < 150; ++i) {
        assert(fputs(note, file) >= 0);
    }
    assert(fputs("fast_text = off\n", file) >= 0);
    assert(fputs("shop_sale.percent = 50\n", file) >= 0);
    assert(fputs("shop_sale.percent = 35\n", file) >= 0);
    assert(fclose(file) == 0);
    assert(strlen(note) * 150 > 8192);

    kj_cheats_list changes = {.count = 1};
    strcpy(changes.cheats[0].name, "fast_text");
    changes.cheats[0].on = true;
    assert(kj_cheats_change(&changes));
    char *saved = read_text(config_path);
    assert(strlen(saved) < 8192);
    assert(strstr(saved, "fast_text = on\n") != NULL);
    assert(strstr(saved, "shop_sale.percent = 35\n") != NULL);
    assert(strstr(saved, "shop_sale.percent = 50") == NULL);
    assert(strstr(saved, "#") == NULL);
    free(saved);
    kj_cheats_load(folder, "heartgold", 11);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
}

/* A failed write must be visible to the caller, not swallowed. */
static void test_write_failure(const char *folder) {
    char config_path[512], block[512];
    snprintf(config_path, sizeof(config_path), "%s/cheats.txt", folder);
    snprintf(block, sizeof(block), "%s/cheats.txt.new", folder);
    write_text(config_path, "fast_text = off\n");
    assert(mkdir(block, 0755) == 0); /* fopen("wb") cannot open a directory */

    game_log[0] = '\0';
    kj_cheats_list changes = {.count = 1};
    strcpy(changes.cheats[0].name, "fast_text");
    changes.cheats[0].on = true;
    assert(!kj_cheats_change(&changes));
    assert(game_logged("can't be written to cheats.txt"));

    kj_cheats_load(folder, "heartgold", 11);
    kj_cheats_set_switch(NITRO_PORT_CHEAT_MENU, true);
    assert(NitroPort_MenuOpen());
    assert(NitroPort_MenuPress(NITRO_PORT_MENU_KEY_A) != 0); /* Cheats */
    assert(NitroPort_MenuPress(NITRO_PORT_MENU_KEY_A) != 0); /* toggle one */
    game_log[0] = '\0';
    assert(!NitroPort_MenuClose());
    assert(game_logged("the menu could not save its changes"));
    assert(rmdir(block) == 0);

    /* With the write path clear, the same menu action succeeds and reports 1. */
    kj_cheats_load(folder, "heartgold", 11);
    kj_cheats_set_switch(NITRO_PORT_CHEAT_MENU, true);
    assert(NitroPort_MenuOpen());
    assert(NitroPort_MenuPress(NITRO_PORT_MENU_KEY_A) != 0); /* Cheats */
    assert(NitroPort_MenuPress(NITRO_PORT_MENU_KEY_A) != 0); /* toggle one */
    assert(NitroPort_MenuClose());
    assert_config_line(folder, "fast_text = on");
}

/* The chart walk and both indices are bounded; a damaged chart leaves the
 * game's own table alone. */
static void test_chart_bounds(void) {
    enum { ROWS = 330 };
    unsigned char chart[ROWS + 1][3];
    memset(chart, 0, sizeof(chart));
    for (int i = 0; i < ROWS; ++i) {
        chart[i][0] = (unsigned char)(i % 17);
        chart[i][1] = (unsigned char)((i * 7) % 17);
        chart[i][2] = 10;
    }
    chart[ROWS][0] = 0x11; /* sentinel past the row bound */

    const kj_scripts_config config = {.game = "heartgold", .seed = 3};
    assert(kj_scripts_open(&config));
    assert(run_source("inverse", "on.type_matchup(function(e) e.percent = 200 end)"));
    game_log[0] = '\0';
    assert(NitroPort_AskTypeChart((const unsigned char(*)[3])chart) == chart);
    assert(game_logged("type chart has no end mark in 330 rows"));
    assert(chart[ROWS][0] == 0x11);
    kj_scripts_close();

    unsigned char bad[][3] = {{0, 5, 5}, {20, 1, 10}, {0xFF, 0xFF, 0}};
    assert(kj_scripts_open(&config));
    assert(run_source("inverse", "on.type_matchup(function(e) e.percent = 200 end)"));
    assert(NitroPort_AskTypeChart(bad) == bad);
    unsigned char bad_defend[][3] = {{0, 5, 5}, {1, 99, 10}, {0xFF, 0xFF, 0}};
    assert(NitroPort_AskTypeChart(bad_defend) == bad_defend);
    kj_scripts_close();
}

/* AskMoveset promises a gapless, non-empty moveset whenever it reports a
 * change, and reports 0 when nothing actually changed. */
static void test_moveset_contract(void) {
    const kj_scripts_config config = {.game = "heartgold", .seed = 3};
    int moves[4] = {33, 0, 45, 0}, item = 17;

    assert(kj_scripts_open(&config));
    assert(run_source("item_only", "on.moveset(function(e) e.item = item.LIGHT_BALL end)"));
    assert(NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item));
    assert(moves[0] == 33 && moves[1] == 45 && moves[2] == 0 && moves[3] == 0);
    assert(item != 17);
    kj_scripts_close();

    assert(kj_scripts_open(&config));
    assert(run_source("zero",
                      "on.moveset(function(e) e.move1, e.move2, e.move3, e.move4 = 0, 0, 0, 0 "
                      "end)"));
    moves[0] = 33;
    moves[1] = 0;
    moves[2] = 45;
    moves[3] = 0;
    assert(NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item));
    assert(moves[0] == 33 && moves[1] == 0 && moves[2] == 0 && moves[3] == 0);
    kj_scripts_close();

    assert(kj_scripts_open(&config));
    assert(run_source("dups", "on.moveset(function(e) e.move1 = 98; e.move2 = 98; "
                              "e.move3 = 0; e.move4 = 85 end)"));
    moves[0] = 33;
    moves[1] = 0;
    moves[2] = 45;
    moves[3] = 0;
    assert(NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item));
    assert(moves[0] == 98 && moves[1] == 85 && moves[2] == 0 && moves[3] == 0);
    kj_scripts_close();

    assert(kj_scripts_open(&config));
    assert(run_source("same", "on.moveset(function(e) end)"));
    moves[0] = 98;
    moves[1] = 85;
    moves[2] = 0;
    moves[3] = 0;
    const int old_item = item;
    assert(!NitroPort_AskMoveset(NITRO_PORT_ORIGIN_WILD, 0, 25, 5, moves, &item));
    assert(item == old_item);
    kj_scripts_close();
}

int main(void) {
    char *folder = make_folder();
    test_lua_and_config(folder);
    test_new_recovery(folder);
    test_large_config(folder);
    test_write_failure(folder);
    test_chart_bounds();
    test_moveset_contract();
    remove_tree(folder);
    free(folder);
    return 0;
}
