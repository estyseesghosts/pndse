/*
 * menu.c: the pages of the port's own menu, as rows of text and what a button
 * does on them. nitro_port_menu.h says how the games show it.
 */

#include "app/cheats.h"
#include "cheats/names.h"
#include "cheats/scripts.h"
#include "cheats/settings.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "compat/nitro/include/nitro_port_menu.h"
#include "diagnostics/log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NATURES 25
#define STATS 6
#define NO_MOVE (-1)
#define NO_DIGIT (-1)
#define PAGE_ROWS_MAX 100

typedef enum {
    PAGE_MAIN,
    PAGE_CHEATS,
    PAGE_SETTINGS, /* of one cheat: on or off, then what it says it has */
    PAGE_PARTY,
    PAGE_MON,
    PAGE_VALUES,
    PAGE_FORGET,
    PAGE_ITEMS,
    PAGE_SAVES,
    PAGE_PUT_BACK,
    PAGE_SCRIPT, /* one that a cheat script fills */
    PAGE_COUNT,
} page_id;

enum { MAIN_CHEATS, MAIN_PARTY, MAIN_ITEMS, MAIN_BOXES, MAIN_SAVES, MAIN_ROWS };
enum { MON_RENAME, MON_RELEARN, MON_FORGET, MON_NATURE, MON_ABILITY, MON_VALUES, MON_ROWS };
enum { FORGET_KEEP, FORGET_FORGET, FORGET_ROWS };
enum { PUT_BACK_NO, PUT_BACK_YES, PUT_BACK_ROWS };

typedef struct {
    page_id page;
    struct {
        int row, top;
    } at[PAGE_COUNT]; /* where the player was on each page */

    kj_cheats_list cheats; /* as they are now on the page */
    uint8_t was_on[KJ_CHEATS_MAX];

    int cheat; /* the one whose settings these are */
    kj_setting settings[KJ_SETTINGS_MAX];
    int setting_count;
    bool settings_changed; /* on this page */
    bool settings_written; /* on any, so the cheats must start again */
    int digit;             /* the one being changed from 0, or NO_DIGIT */
    kj_setting before;     /* the setting as it was before its digits changed */

    int slot;
    bool mon_known; /* `mon` is about `slot`, and not about an Egg */
    NitroPortMonDetails mon;
    int nature, which_ability; /* what the page shows, until A sets it */
    int move;                  /* the one to forget */

    int item;    /* the one to use */
    int backups; /* how many there are */
    int backup;  /* the one to put back */
    enum { BACKUP_IDLE, BACKUP_MADE, BACKUP_FAILED } backup_state;

    int script_page;
    kj_page_row *script_rows; /* only while PAGE_SCRIPT is open */
    int script_row_count;
} menu_state;

static menu_state *s_menu;

/* ------------------------------------------------------------------- words */

static bool is_short_form(const char *word, size_t length) {
    static const char *const k_words[] = {"hp", "hm", "hms", "tm", "tms", "pp", "ev", "ivs", "ai"};
    char lower[4];

    if (length >= sizeof(lower)) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        lower[i] = (char)tolower((unsigned char)word[i]);
    }
    lower[length] = '\0';
    for (size_t i = 0; i < sizeof(k_words) / sizeof(k_words[0]); ++i) {
        if (strcmp(k_words[i], lower) == 0) {
            return true;
        }
    }
    return false;
}

/* SP_ATTACK, fast_hp_bars and good_ivs become Sp Attack, Fast HP Bars and Good
 * IVs. */
static void put_name(const char *name, unsigned short out[NITRO_PORT_MENU_TEXT]) {
    char text[NITRO_PORT_MENU_TEXT];
    size_t n = 0;

    while (name[n] != '\0' && n < sizeof(text) - 1) {
        const size_t length = strcspn(name + n, "_");
        const bool capitals = is_short_form(name + n, length);
        for (size_t i = 0; i < length && n < sizeof(text) - 1; ++i, ++n) {
            const unsigned char c = (unsigned char)name[n];
            const bool plural = i == 2 && c == 's'; /* HMs, TMs, IVs */
            text[n] = (char)((capitals && !plural) || i == 0 ? toupper(c) : tolower(c));
        }
        if (name[n] == '_' && n < sizeof(text) - 1) {
            text[n++] = ' ';
        }
    }
    text[n] = '\0';
    NitroPort_EncodeText(text, out, NITRO_PORT_MENU_TEXT);
}

static void put_text(const char *text, unsigned short out[NITRO_PORT_MENU_TEXT]) {
    NitroPort_EncodeText(text, out, NITRO_PORT_MENU_TEXT);
}

static void put_number_name(const char *table, int number,
                            unsigned short out[NITRO_PORT_MENU_TEXT]) {
    for (int i = 0; i < KJ_NAME_TABLES; ++i) {
        if (strcmp(kj_name_tables[i].lua_name, table) == 0) {
            const char *name = kj_name_of(&kj_name_tables[i], number);
            put_name(name != NULL ? name : "-", out);
        }
    }
}

/* A value as the menu shows it: Old Rod, Eevee, or 0[1]33 while its digits
 * change. */
static void put_setting(const kj_setting *setting, int digit,
                        unsigned short out[NITRO_PORT_MENU_TEXT]) {
    char text[KJ_SETTING_VALUE], marked[NITRO_PORT_MENU_TEXT];

    if (digit != NO_DIGIT) {
        const int digits = kj_setting_digits(setting);
        const int at = digits - 1 - digit;
        snprintf(text, sizeof(text), "%0*d", digits, setting->value);
        snprintf(marked, sizeof(marked), "%.*s(%c)%s", at, text, text[at], text + at + 1);
        put_text(marked, out);
        return;
    }
    kj_setting_text(setting, text);
    if (setting->other[0] == '\0' && setting->kind == KJ_SETTING_SPECIES) {
        put_number_name("species", setting->value, out);
    } else {
        put_name(text, out);
    }
}

/* ------------------------------------------------------------- the Pokemon */

static void read_mon(void) {
    s_menu->mon_known = s_menu->slot < NitroPort_GamePartyCount() &&
                        NitroPort_GameMonDetails(s_menu->slot, &s_menu->mon) != 0;
    if (s_menu->mon_known) {
        const NitroPortMonDetails *mon = &s_menu->mon;
        s_menu->nature = mon->nature;
        s_menu->which_ability = mon->abilities[1] != 0 && mon->ability == mon->abilities[1];
    }
}

static bool mon_is_changed(void) {
    const NitroPortMonDetails *mon = &s_menu->mon;
    return s_menu->nature != mon->nature ||
           (mon->abilities[1] != 0 && mon->abilities[s_menu->which_ability] != mon->ability);
}

/* ---------------------------------------------------------------- the rows */

static int usable_items(void) {
    int count = 0;
    while (NitroPort_GameUsableItem(count) != 0) {
        ++count;
    }
    return count;
}

static int row_count(void) {
    switch (s_menu->page) {
    case PAGE_MAIN:
        return MAIN_ROWS + kj_scripts_page_count();
    case PAGE_ITEMS:
        return usable_items();
    case PAGE_SAVES:
        return 1 + s_menu->backups;
    case PAGE_PUT_BACK:
        return PUT_BACK_ROWS;
    case PAGE_SCRIPT:
        return s_menu->script_row_count;
    case PAGE_CHEATS:
        return s_menu->cheats.count;
    case PAGE_SETTINGS:
        return 1 + s_menu->setting_count;
    case PAGE_PARTY:
        return NitroPort_GamePartyCount();
    case PAGE_MON:
        return MON_ROWS;
    case PAGE_VALUES:
        return STATS;
    case PAGE_FORGET:
        return FORGET_ROWS;
    case PAGE_COUNT:
        break;
    }
    return 0;
}

static void main_row(int row, NitroPortMenuRow *out) {
    static const char *const k_names[MAIN_ROWS] = {"Cheats", "Pokemon", "Key Items", "PC Boxes",
                                                   "Save Backups"};
    if (row >= MAIN_ROWS) {
        put_text(kj_scripts_page_title(row - MAIN_ROWS), out->left);
        return;
    }
    put_text(k_names[row], out->left);
    if (row == MAIN_BOXES && !NitroPort_GameBoxesAllowed()) {
        put_text("Not here", out->right);
    }
}

static void mon_row(int row, NitroPortMenuRow *out) {
    static const char *const k_names[MON_ROWS] = {
        "Rename", "Relearn a Move", "Forget a Move", "Nature", "Ability", "IVs and EVs",
    };
    const NitroPortMonDetails *mon = &s_menu->mon;

    put_text(k_names[row], out->left);
    if ((row == MON_RELEARN && !mon->can_relearn) || (row == MON_FORGET && !mon->can_forget)) {
        put_text("None", out->right);
    } else if (row == MON_NATURE) {
        put_number_name("nature", s_menu->nature, out->right);
    } else if (row == MON_ABILITY) {
        put_number_name("ability",
                        mon->abilities[1] != 0 ? mon->abilities[s_menu->which_ability]
                                               : mon->ability,
                        out->right);
    }
}

static void settings_row(int row, NitroPortMenuRow *out) {
    if (row == 0) {
        put_text("Turned on", out->left);
        put_text(s_menu->cheats.cheats[s_menu->cheat].on ? "Yes" : "No", out->right);
        return;
    }
    const kj_setting *setting = &s_menu->settings[row - 1];
    const bool editing = s_menu->digit != NO_DIGIT && row == s_menu->at[PAGE_SETTINGS].row;
    if (editing && setting->kind == KJ_SETTING_SPECIES) {
        put_number_name("species", setting->value, out->left);
    } else {
        put_text(setting->label, out->left);
    }
    put_setting(setting, editing ? s_menu->digit : NO_DIGIT, out->right);
}

static void save_row(int row, NitroPortMenuRow *out) {
    static const char *const k_states[] = {
        [BACKUP_IDLE] = "", [BACKUP_MADE] = "Done", [BACKUP_FAILED] = "Not now"};
    char name[NITRO_PORT_MENU_TEXT];

    if (row == 0) {
        put_text("Back up now", out->left);
        put_text(k_states[s_menu->backup_state], out->right);
        return;
    }
    NitroPort_BackupName(row - 1, name, sizeof(name));
    put_text(name, out->left);
    put_text(NitroPort_BackupIsAutomatic(row - 1) ? "Auto" : "", out->right);
}

/* A nature raises one stat by a tenth and lowers another. Its number counts
 * both, in the order of `stat`; the same one twice does nothing. */
static void value_row(int row, NitroPortMenuRow *out) {
    static const char *const k_names[STATS] = {"HP",    "Attack",    "Defense",
                                               "Speed", "Sp Attack", "Sp Defense"};
    const NitroPortMonDetails *mon = &s_menu->mon;
    const int raised = mon->nature / 5 + 1;
    const int lowered = mon->nature % 5 + 1;
    const char *sign = "";
    char text[NITRO_PORT_MENU_TEXT];

    if (raised != lowered) {
        sign = row == raised ? " +" : row == lowered ? " -" : "";
    }
    snprintf(text, sizeof(text), "%s%s", k_names[row], sign);
    put_text(text, out->left);
    snprintf(text, sizeof(text), "IV %d  EV %d", mon->iv[row], mon->ev[row]);
    put_text(text, out->right);
}

void NitroPort_MenuTitle(unsigned short out[NITRO_PORT_MENU_TEXT]) {
    static const char *const k_titles[PAGE_COUNT] = {[PAGE_MAIN] = "Menu",
                                                     [PAGE_CHEATS] = "Cheats",
                                                     [PAGE_PARTY] = "Pokemon",
                                                     [PAGE_ITEMS] = "Key Items",
                                                     [PAGE_SAVES] = "Save Backups"};

    if (s_menu->page == PAGE_MON && mon_is_changed()) {
        put_text("A: Change  B: Undo", out);
    } else if (s_menu->page == PAGE_SETTINGS && s_menu->digit != NO_DIGIT) {
        put_text("A: Done  B: Undo", out);
    } else if (s_menu->page == PAGE_SETTINGS) {
        put_name(s_menu->cheats.cheats[s_menu->cheat].name, out);
    } else if (s_menu->page == PAGE_FORGET) {
        put_text("Forget this move?", out);
    } else if (s_menu->page == PAGE_PUT_BACK) {
        put_text("Back to this save?", out);
    } else if (s_menu->page == PAGE_SCRIPT) {
        put_text(kj_scripts_page_title(s_menu->script_page), out);
    } else if (k_titles[s_menu->page] != NULL) {
        put_text(k_titles[s_menu->page], out);
    } else {
        NitroPort_GameMonName(s_menu->slot, out, NITRO_PORT_MENU_TEXT);
    }
}

int NitroPort_MenuRow(int row, NitroPortMenuRow *out) {
    const int index = s_menu->at[s_menu->page].top + row;
    NitroPortMonDetails unused;

    if (index >= row_count()) {
        return 0;
    }
    put_text("", out->left);
    put_text("", out->right);
    out->selected = index == s_menu->at[s_menu->page].row;
    switch (s_menu->page) {
    case PAGE_MAIN:
        main_row(index, out);
        break;
    case PAGE_CHEATS:
        put_name(s_menu->cheats.cheats[index].name, out->left);
        put_text(s_menu->cheats.cheats[index].on ? "On" : "Off", out->right);
        break;
    case PAGE_SETTINGS:
        settings_row(index, out);
        break;
    case PAGE_PARTY:
        NitroPort_GameMonName(index, out->left, NITRO_PORT_MENU_TEXT);
        if (!NitroPort_GameMonDetails(index, &unused)) {
            put_text("-", out->right);
        }
        break;
    case PAGE_MON:
        mon_row(index, out);
        break;
    case PAGE_VALUES:
        value_row(index, out);
        break;
    case PAGE_ITEMS:
        put_number_name("item", NitroPort_GameUsableItem(index), out->left);
        break;
    case PAGE_SAVES:
        save_row(index, out);
        break;
    case PAGE_PUT_BACK:
        put_text(index == PUT_BACK_NO ? "Keep playing" : "Go back and quit", out->left);
        break;
    case PAGE_SCRIPT:
        put_text(s_menu->script_rows[index].left, out->left);
        put_text(s_menu->script_rows[index].right, out->right);
        break;
    case PAGE_FORGET:
        if (index == FORGET_KEEP) {
            put_text("Keep it", out->left);
        } else {
            put_text("Forget", out->left);
            NitroPort_GameMonMoveName(s_menu->slot, s_menu->move, out->right, NITRO_PORT_MENU_TEXT);
        }
        break;
    case PAGE_COUNT:
        break;
    }
    return 1;
}

/* -------------------------------------------------------------- the buttons */

static int go_to(page_id page) {
    s_menu->page = page;
    return NITRO_PORT_MENU_REDRAW;
}

static int go_to_start_of(page_id page) {
    s_menu->at[page].row = 0;
    s_menu->at[page].top = 0;
    return go_to(page);
}

/* Moves the cursor, by one around the ends or by a window's height up to them,
 * and keeps it in the window. */
static int move_cursor(int by, bool wrap) {
    const int count = row_count();
    int row = s_menu->at[s_menu->page].row + by;
    int top = s_menu->at[s_menu->page].top;

    if (count == 0) {
        return NITRO_PORT_MENU_STAY;
    }
    if (wrap) {
        row = (row + count) % count;
    } else {
        row = row < 0 ? 0 : row >= count ? count - 1 : row;
    }
    if (row == s_menu->at[s_menu->page].row) {
        return NITRO_PORT_MENU_STAY;
    }
    if (row < top) {
        top = row;
    } else if (row >= top + NITRO_PORT_MENU_ROWS) {
        top = row - NITRO_PORT_MENU_ROWS + 1;
    }
    s_menu->at[s_menu->page].row = row;
    s_menu->at[s_menu->page].top = top;
    return NITRO_PORT_MENU_REDRAW;
}

static void close_script_page(void) {
    free(s_menu->script_rows);
    s_menu->script_rows = NULL;
    s_menu->script_row_count = 0;
}

static int open_script_page(int page) {
    s_menu->script_rows = calloc(PAGE_ROWS_MAX, sizeof(*s_menu->script_rows));
    if (s_menu->script_rows == NULL) {
        return NITRO_PORT_MENU_STAY;
    }
    s_menu->script_page = page;
    s_menu->script_row_count = kj_scripts_page_rows(page, s_menu->script_rows, PAGE_ROWS_MAX);
    if (s_menu->script_row_count == 0) {
        close_script_page(); /* nothing to show, or it failed and is off now */
        s_menu->at[PAGE_MAIN].row = 0;
        s_menu->at[PAGE_MAIN].top = 0;
        return NITRO_PORT_MENU_REDRAW;
    }
    return go_to_start_of(PAGE_SCRIPT);
}

static int press_save(int row) {
    if (row == 0) {
        s_menu->backup_state = NitroPort_BackupMake() ? BACKUP_MADE : BACKUP_FAILED;
        s_menu->backups = NitroPort_BackupCount();
        return NITRO_PORT_MENU_REDRAW;
    }
    s_menu->backup = row - 1;
    return go_to_start_of(PAGE_PUT_BACK);
}

static int press_put_back(int row) {
    if (row == PUT_BACK_YES && NitroPort_BackupPutBack(s_menu->backup)) {
        return NITRO_PORT_MENU_QUIT;
    }
    s_menu->backups = NitroPort_BackupCount();
    return go_to_start_of(PAGE_SAVES);
}

static int press_main(int row) {
    if (row >= MAIN_ROWS) {
        return open_script_page(row - MAIN_ROWS);
    }
    switch (row) {
    case MAIN_ITEMS:
        return usable_items() > 0 ? go_to(PAGE_ITEMS) : NITRO_PORT_MENU_STAY;
    case MAIN_SAVES:
        s_menu->backup_state = BACKUP_IDLE;
        s_menu->backups = NitroPort_BackupCount();
        return go_to_start_of(PAGE_SAVES);
    case MAIN_CHEATS:
        return go_to(PAGE_CHEATS);
    case MAIN_PARTY:
        return NitroPort_GamePartyCount() > 0 ? go_to(PAGE_PARTY) : NITRO_PORT_MENU_STAY;
    default:
        return NitroPort_GameBoxesAllowed() ? NITRO_PORT_MENU_BOXES : NITRO_PORT_MENU_STAY;
    }
}

static int press_mon(int row) {
    const NitroPortMonDetails *mon = &s_menu->mon;

    if (mon_is_changed()) {
        NitroPort_GameSetMonNature(s_menu->slot, s_menu->nature, s_menu->which_ability);
        read_mon();
        return NITRO_PORT_MENU_REDRAW;
    }
    switch (row) {
    case MON_RENAME:
        return NITRO_PORT_MENU_RENAME;
    case MON_RELEARN:
        return mon->can_relearn ? NITRO_PORT_MENU_RELEARN : NITRO_PORT_MENU_STAY;
    case MON_FORGET:
        return mon->can_forget ? NITRO_PORT_MENU_FORGET : NITRO_PORT_MENU_STAY;
    case MON_VALUES:
        return go_to_start_of(PAGE_VALUES);
    default:
        return NITRO_PORT_MENU_STAY;
    }
}

/* A cheat without settings only goes on or off. */
static int press_cheat(int row) {
    if (row >= s_menu->cheats.count) {
        return NITRO_PORT_MENU_STAY;
    }
    s_menu->setting_count = kj_cheats_settings(s_menu->cheats.cheats[row].name, s_menu->settings);
    if (s_menu->setting_count == 0) {
        s_menu->cheats.cheats[row].on = !s_menu->cheats.cheats[row].on;
        return NITRO_PORT_MENU_REDRAW;
    }
    s_menu->cheat = row;
    s_menu->settings_changed = false;
    s_menu->digit = NO_DIGIT;
    return go_to_start_of(PAGE_SETTINGS);
}

static int step_setting(int row, int by) {
    if (row == 0) {
        s_menu->cheats.cheats[s_menu->cheat].on = !s_menu->cheats.cheats[s_menu->cheat].on;
    } else {
        kj_setting_step(&s_menu->settings[row - 1], by);
        s_menu->settings_changed = true;
    }
    return NITRO_PORT_MENU_REDRAW;
}

/* A changes a word, and opens and closes the digits of a number. */
static int press_setting(int row) {
    if (row == 0 || kj_setting_digits(&s_menu->settings[row - 1]) == 0) {
        return step_setting(row, 1);
    }
    if (s_menu->digit != NO_DIGIT) {
        s_menu->digit = NO_DIGIT;
        return NITRO_PORT_MENU_REDRAW;
    }
    s_menu->before = s_menu->settings[row - 1];
    kj_setting_turn_digit(&s_menu->settings[row - 1], 0, 0); /* into the range */
    s_menu->digit = 0;
    return NITRO_PORT_MENU_REDRAW;
}

static int press_digit(int key) {
    const int row = s_menu->at[PAGE_SETTINGS].row;
    kj_setting *setting = &s_menu->settings[row - 1];
    const int digits = kj_setting_digits(setting);

    switch (key) {
    case NITRO_PORT_MENU_KEY_UP:
    case NITRO_PORT_MENU_KEY_DOWN:
        kj_setting_turn_digit(setting, s_menu->digit, key == NITRO_PORT_MENU_KEY_UP ? 1 : -1);
        s_menu->settings_changed = true;
        break;
    case NITRO_PORT_MENU_KEY_LEFT:
        s_menu->digit = (s_menu->digit + 1) % digits;
        break;
    case NITRO_PORT_MENU_KEY_RIGHT:
        s_menu->digit = (s_menu->digit + digits - 1) % digits;
        break;
    case NITRO_PORT_MENU_KEY_B:
        *setting = s_menu->before;
        s_menu->digit = NO_DIGIT;
        break;
    default:
        return press_setting(row);
    }
    return NITRO_PORT_MENU_REDRAW;
}

/* The page's settings go to the card when the player leaves it. */
static void keep_settings(void) {
    if (s_menu->page == PAGE_SETTINGS && s_menu->settings_changed) {
        s_menu->settings_written |= kj_cheats_write_settings(
            s_menu->cheats.cheats[s_menu->cheat].name, s_menu->settings, s_menu->setting_count);
        s_menu->settings_changed = false;
    }
}

static int press_a(void) {
    const int row = s_menu->at[s_menu->page].row;

    switch (s_menu->page) {
    case PAGE_MAIN:
        return press_main(row);
    case PAGE_CHEATS:
        return press_cheat(row);
    case PAGE_SETTINGS:
        return press_setting(row);
    case PAGE_PARTY:
        s_menu->slot = row;
        read_mon();
        return s_menu->mon_known ? go_to_start_of(PAGE_MON) : NITRO_PORT_MENU_STAY;
    case PAGE_MON:
        return press_mon(row);
    case PAGE_FORGET:
        if (row == FORGET_FORGET) {
            NitroPort_GameForgetMove(s_menu->slot, s_menu->move);
            read_mon();
        }
        return go_to(PAGE_MON);
    case PAGE_ITEMS:
        s_menu->item = NitroPort_GameUsableItem(row);
        return NITRO_PORT_MENU_USE_ITEM;
    case PAGE_SAVES:
        return press_save(row);
    case PAGE_PUT_BACK:
        return press_put_back(row);
    case PAGE_VALUES:
    case PAGE_SCRIPT:
    case PAGE_COUNT:
        break;
    }
    return NITRO_PORT_MENU_STAY;
}

static int press_b(void) {
    switch (s_menu->page) {
    case PAGE_SCRIPT:
        close_script_page();
        return go_to(PAGE_MAIN);
    case PAGE_SETTINGS:
        keep_settings();
        return go_to(PAGE_CHEATS);
    case PAGE_PUT_BACK:
        return go_to(PAGE_SAVES);
    case PAGE_CHEATS:
    case PAGE_PARTY:
    case PAGE_ITEMS:
    case PAGE_SAVES:
        return go_to(PAGE_MAIN);
    case PAGE_MON:
        if (mon_is_changed()) {
            read_mon();
            return NITRO_PORT_MENU_REDRAW;
        }
        return go_to(PAGE_PARTY);
    case PAGE_VALUES:
    case PAGE_FORGET:
        return go_to(PAGE_MON);
    case PAGE_MAIN:
    case PAGE_COUNT:
        break;
    }
    return NITRO_PORT_MENU_CLOSE;
}

static int press_sideways(int by) {
    const int row = s_menu->at[s_menu->page].row;

    if (s_menu->page == PAGE_SETTINGS) {
        return step_setting(row, by);
    }
    if (s_menu->page != PAGE_MON) {
        return move_cursor(by * NITRO_PORT_MENU_ROWS, false);
    }
    if (row == MON_NATURE) {
        s_menu->nature = (s_menu->nature + by + NATURES) % NATURES;
        return NITRO_PORT_MENU_REDRAW;
    }
    if (row == MON_ABILITY && s_menu->mon.abilities[1] != 0) {
        s_menu->which_ability ^= 1;
        return NITRO_PORT_MENU_REDRAW;
    }
    return NITRO_PORT_MENU_STAY;
}

int NitroPort_MenuPress(int key) {
    if (s_menu->page == PAGE_SETTINGS && s_menu->digit != NO_DIGIT) {
        return press_digit(key);
    }
    switch (key) {
    case NITRO_PORT_MENU_KEY_UP:
        return move_cursor(-1, true);
    case NITRO_PORT_MENU_KEY_DOWN:
        return move_cursor(1, true);
    case NITRO_PORT_MENU_KEY_LEFT:
        return press_sideways(-1);
    case NITRO_PORT_MENU_KEY_RIGHT:
        return press_sideways(1);
    case NITRO_PORT_MENU_KEY_A:
        return press_a();
    case NITRO_PORT_MENU_KEY_B:
        return press_b();
    default:
        return NITRO_PORT_MENU_STAY;
    }
}

int NitroPort_MenuItem(void) {
    return s_menu->item;
}

int NitroPort_MenuSlot(void) {
    return s_menu->slot;
}

void NitroPort_MenuReturned(int move) {
    if (s_menu->page != PAGE_MON) {
        return;
    }
    read_mon();
    if (!s_menu->mon_known) {
        go_to_start_of(PAGE_PARTY);
    } else if (move != NO_MOVE) {
        s_menu->move = move;
        go_to_start_of(PAGE_FORGET);
    }
}

/* ---------------------------------------------------------------- lifetime */

/* The menu can't turn itself off, or there would be no way back. */
static void hide_menu_cheat(kj_cheats_list *list) {
    int kept = 0;
    for (int i = 0; i < list->count; ++i) {
        if (strcmp(list->cheats[i].name, "menu") != 0) {
            list->cheats[kept++] = list->cheats[i];
        }
    }
    list->count = kept;
}

int NitroPort_MenuIsOpen(void) {
    return s_menu != NULL;
}

int NitroPort_MenuOpen(void) {
    if (!NitroPort_Cheat(NITRO_PORT_CHEAT_MENU)) {
        return 0;
    }
    s_menu = calloc(1, sizeof(*s_menu));
    if (s_menu == NULL) {
        return 0;
    }
    kj_cheats_list_all(&s_menu->cheats);
    hide_menu_cheat(&s_menu->cheats);
    for (int i = 0; i < s_menu->cheats.count; ++i) {
        s_menu->was_on[i] = s_menu->cheats.cheats[i].on;
    }
    return 1;
}

int NitroPort_MenuClose(void) {
    kj_cheats_list *list = &s_menu->cheats;
    int changed = 0;
    int ok = 1;

    keep_settings();
    for (int i = 0; i < list->count; ++i) {
        if (list->cheats[i].on != (s_menu->was_on[i] != 0)) {
            list->cheats[changed++] = list->cheats[i];
        }
    }
    list->count = changed;
    if (changed > 0 || s_menu->settings_written) {
        /* Report a failed write to the caller as well as logging it, so the
         * game need not believe the toggle took effect. */
        if (!kj_cheats_change(list)) {
            kj_log("[cheats] the menu could not save its changes to cheats.txt");
            ok = 0;
        }
    }
    close_script_page();
    free(s_menu);
    s_menu = NULL;
    return ok;
}
