/*
 * cheats.c: the list of cheats to turn on, read from the SD card at startup
 * and written again when the player changes it in the menu.
 *
 *   sdmc:/3ds/<port>/cheats/cheats.txt
 *       hm_without_move = on       a built-in switch
 *       level_cap = on             the script level_cap.lua beside it
 *       level_cap.limit = 30       a setting of that script
 *
 * Independent of libctru, so tests/native compiles it directly.
 */

#include "app/cheats.h"

#include "app/keyvalue.h"
#include "cheats/scripts.h"
#include "cheats/state.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "diagnostics/log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHEATS_MAX_FILE 8192
/* Menu edits can read a larger cheats.txt so write_list can compact it back
 * under the size kj_cheats_load accepts. */
#define CHEATS_EDIT_MAX_FILE (64 * 1024)
#define SCRIPT_MAX_FILE (32 * 1024)

static const char *const s_names[NITRO_PORT_CHEAT_COUNT] = {
    [NITRO_PORT_CHEAT_FAST_TEXT] = "fast_text",
    [NITRO_PORT_CHEAT_FAST_HP_BARS] = "fast_hp_bars",
    [NITRO_PORT_CHEAT_NO_LOW_HP_BEEP] = "no_low_hp_beep",
    [NITRO_PORT_CHEAT_ALWAYS_RUN] = "always_run",
    [NITRO_PORT_CHEAT_WALK_THROUGH_WALLS] = "walk_through_walls",
    [NITRO_PORT_CHEAT_HM_WITHOUT_MOVE] = "hm_without_move",
    [NITRO_PORT_CHEAT_FAST_HEAL] = "fast_heal",
    [NITRO_PORT_CHEAT_SET_MODE] = "set_mode",
    [NITRO_PORT_CHEAT_TYPE_HINTS] = "type_hints",
    [NITRO_PORT_CHEAT_REPEL_PROMPT] = "repel_prompt",
    [NITRO_PORT_CHEAT_MENU] = "menu",
    [NITRO_PORT_CHEAT_BIKE_ANYWHERE] = "bike_anywhere",
    [NITRO_PORT_CHEAT_FLY_ANYWHERE] = "fly_anywhere",
    [NITRO_PORT_CHEAT_LIGHT_CAVES] = "light_caves",
    [NITRO_PORT_CHEAT_FAST_WALK] = "fast_walk",
    [NITRO_PORT_CHEAT_FORGET_HMS] = "forget_hms",
    [NITRO_PORT_CHEAT_FAST_FORWARD] = "fast_forward",
    [NITRO_PORT_CHEAT_SKIP_SCENES] = "skip_scenes",
    [NITRO_PORT_CHEAT_BATTLE_INFO] = "battle_info",
    [NITRO_PORT_CHEAT_SAVE_BACKUPS] = "save_backups",
    [NITRO_PORT_CHEAT_USE_ANOTHER] = "use_another",
};

_Static_assert(NITRO_PORT_CHEAT_COUNT <= 32, "the switches are kept in one 32-bit word");
_Static_assert(KJ_CHEATS_MAX <= KJ_SCRIPTS_MAX && KJ_CHEAT_NAME_MAX <= KJ_SCRIPT_NAME_MAX,
               "every cheat in the list may be a script");

/* The scripts in the folder, listed once: every fopen of a file that isn't
 * there costs ~33 ms on the console, and most cheats are switches without a
 * script. Not complete when the folder couldn't be read or has too many. */
#define SCRIPT_FILES_MAX 192
static struct {
    char names[SCRIPT_FILES_MAX][KJ_CHEAT_NAME_MAX + 1];
    int count;
    bool complete;
} s_files;

static uint32_t s_on;
static bool s_paused;
/* cheats.txt has settings that the running scripts haven't read. */
static bool s_settings_waiting;

/* What kj_cheats_load was given, to do it again. */
static struct {
    char folder[200];
    char game[16];
    uint32_t seed;
} s_source;

/* The save the player is in, for scripts that start later. */
static struct {
    kj_state_key key;
    bool known;
} s_save;

int NitroPort_Cheat(NitroPortCheat cheat) {
    return !s_paused && ((s_on >> cheat) & 1u) != 0;
}

void NitroPort_CheatPause(int paused) {
    s_paused = paused != 0;
}

int NitroPort_CheatsPaused(void) {
    return s_paused;
}

int kj_cheats_find_switch(const char *name) {
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        if (strcmp(name, s_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

void kj_cheats_set_switch(int index, bool on) {
    const uint32_t bit = UINT32_C(1) << index;
    s_on = on ? s_on | bit : s_on & ~bit;
}

/* Copies the name in lower case. False when it could not be a file name. */
static bool read_name(const char *key, size_t length, char name[KJ_CHEAT_NAME_MAX + 1]) {
    if (length == 0 || length > KJ_CHEAT_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = (unsigned char)key[i];
        if (!isalnum(c) && c != '_') {
            return false;
        }
        name[i] = (char)tolower(c);
    }
    name[length] = '\0';
    return true;
}

static bool set_in_list(kj_cheats_list *list, const char *name, bool on) {
    int i = 0;
    while (i < list->count && strcmp(list->cheats[i].name, name) != 0) {
        ++i;
    }
    if (i == KJ_CHEATS_MAX) {
        return false;
    }
    if (i == list->count) {
        ++list->count;
        snprintf(list->cheats[i].name, sizeof(list->cheats[i].name), "%s", name);
    }
    list->cheats[i].on = on;
    return true;
}

void kj_cheats_parse(const char *text, size_t length, kj_cheats_list *list) {
    kj_keyvalue_reader reader;
    const char *key, *value;
    size_t key_n, value_n;

    memset(list, 0, sizeof(*list));
    kj_keyvalue_init(&reader, text, length);
    while (kj_keyvalue_next(&reader, &key, &key_n, &value, &value_n)) {
        char name[KJ_CHEAT_NAME_MAX + 1];
        const bool on = kj_keyvalue_equals(value, value_n, "on");

        if (memchr(key, '.', key_n) != NULL) {
            continue;
        }
        if ((!on && !kj_keyvalue_equals(value, value_n, "off")) || !read_name(key, key_n, name) ||
            !set_in_list(list, name, on)) {
            kj_log("[cheats] line ignored: %.*s = %.*s", (int)key_n, key, (int)value_n, value);
            ++list->rejected;
        }
    }
}

/* Reads a whole file into a new block that the caller frees. NULL when it does
 * not exist, and also, with a line in the log, when it cannot be read or is
 * longer than `limit`. */
static char *read_file(const char *path, size_t limit, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    char *text = malloc(limit + 1);
    bool failed = text == NULL;
    if (!failed) {
        *length = fread(text, 1, limit + 1, file);
        failed = ferror(file) != 0 || *length > limit;
    }
    fclose(file);
    if (failed) {
        kj_log("[cheats] %s can't be read, or is over %u bytes", path, (unsigned)limit);
        free(text);
        return NULL;
    }
    return text;
}

/* Like state.c, the writer leaves a complete .new file when the power goes
 * between writing it and replacing the old one. Recover it when cheats.txt is
 * missing or damaged. */
static char *read_config(const char *path, size_t limit, size_t *length) {
    char other[260];

    char *text = read_file(path, limit, length);
    if (text != NULL) {
        return text;
    }
    snprintf(other, sizeof(other), "%s.new", path);
    return read_file(other, limit, length);
}

static void list_script_files(const char *path) {
    s_files.count = 0;
    s_files.complete = false;
    DIR *folder = opendir(path);
    if (folder == NULL) {
        return;
    }
    const struct dirent *entry;
    bool fits = true;
    errno = 0;
    while (fits && (entry = readdir(folder)) != NULL) {
        char name[KJ_CHEAT_NAME_MAX + 1];
        const char *dot = strrchr(entry->d_name, '.');
        if (dot != NULL && kj_keyvalue_equals(dot, strlen(dot), ".lua") &&
            read_name(entry->d_name, (size_t)(dot - entry->d_name), name)) {
            fits = s_files.count < SCRIPT_FILES_MAX;
            if (fits) {
                memcpy(s_files.names[s_files.count++], name, sizeof(name));
            }
        }
        errno = 0;
    }
    s_files.complete = fits && errno == 0;
    closedir(folder);
}

/* False only when the folder is known not to have the script. */
static bool may_have_script(const char *name) {
    for (int i = 0; i < s_files.count; ++i) {
        if (strcmp(s_files.names[i], name) == 0) {
            return true;
        }
    }
    return !s_files.complete;
}

static char *read_script(const char *folder, const char *name, size_t *length) {
    char path[256];

    if (!may_have_script(name)) {
        return NULL;
    }
    snprintf(path, sizeof(path), "%s/%s.lua", folder, name);
    return read_file(path, SCRIPT_MAX_FILE, length);
}

void kj_cheats_load(const char *folder, const char *game, uint32_t seed) {
    char path[256];
    size_t length = 0;

    s_on = 0;
    s_settings_waiting = false;
    NitroPort_CheatForget();
    kj_scripts_close();
    kj_state_close();
    /* A reload passes these very strings. */
    if (folder != s_source.folder) {
        snprintf(s_source.folder, sizeof(s_source.folder), "%s", folder);
        snprintf(s_source.game, sizeof(s_source.game), "%s", game);
    }
    s_source.seed = seed;
    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    char *text = read_config(path, CHEATS_MAX_FILE, &length);
    if (text == NULL) {
        return;
    }

    kj_cheats_list list;
    bool scripts_open = false;
    kj_cheats_parse(text, length, &list);
    list_script_files(folder);
    for (int i = 0; i < list.count; ++i) {
        const char *name = list.cheats[i].name;
        if (!list.cheats[i].on) {
            continue;
        }
        size_t source_length = 0;
        char *source = read_script(folder, name, &source_length);
        const int index = kj_cheats_find_switch(name);
        if (source != NULL) {
            const kj_scripts_config config = {.game = game, .seed = seed};
            scripts_open = scripts_open || kj_scripts_open(&config);
            kj_scripts_run(name, source, source_length, text, length);
            free(source);
        } else if (index >= 0) {
            kj_cheats_set_switch(index, true);
            kj_log("[cheats] %s is on", name);
        } else {
            kj_log("[cheats] there is no %s.lua and no switch of that name", name);
        }
    }
    free(text);
    if (scripts_open) {
        snprintf(path, sizeof(path), "%s/%s.dat", folder, game);
        kj_state_open(path);
    }
}

/* ------------------------------------------------------------ changing it */

static bool is_on_or_off(const char *value, size_t length) {
    return kj_keyvalue_equals(value, length, "on") || kj_keyvalue_equals(value, length, "off");
}

char *kj_cheats_set_line(const char *text, size_t length, const char *key_wanted, const char *word,
                         size_t *new_length) {
    kj_keyvalue_reader reader;
    const char *key, *value, *old = NULL;
    size_t key_n, value_n, old_n = 0;
    /* A cheat's own line with another word is ignored, so it stays. */
    const bool is_cheat = strchr(key_wanted, '.') == NULL;

    kj_keyvalue_init(&reader, text, length);
    while (kj_keyvalue_next(&reader, &key, &key_n, &value, &value_n)) {
        if (kj_keyvalue_equals(key, key_n, key_wanted) &&
            (!is_cheat || is_on_or_off(value, value_n))) {
            old = value;
            old_n = value_n;
        }
    }

    const size_t word_n = strlen(word);
    const size_t room = length + strlen(key_wanted) + word_n + 8;
    char *out = malloc(room);
    if (out == NULL) {
        return NULL;
    }
    if (old != NULL) {
        const size_t before = (size_t)(old - text);
        const size_t after = length - before - old_n;
        memcpy(out, text, before);
        memcpy(out + before, word, word_n);
        memcpy(out + before + word_n, old + old_n, after);
        *new_length = before + word_n + after;
    } else {
        const bool open_line = length > 0 && text[length - 1] != '\n';
        memcpy(out, text, length);
        const int added = snprintf(out + length, room - length, "%s%s = %s\n",
                                   open_line ? "\n" : "", key_wanted, word);
        *new_length = length + (size_t)added;
    }
    return out;
}

char *kj_cheats_edit(const char *text, size_t length, const char *name, bool on,
                     size_t *new_length) {
    return kj_cheats_set_line(text, length, name, on ? "on" : "off", new_length);
}

static bool in_list(const kj_cheats_list *list, const char *name) {
    for (int i = 0; i < list->count; ++i) {
        if (strcmp(list->cheats[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

static void add_scripts(kj_cheats_list *list) {
    list_script_files(s_source.folder);
    for (int i = 0; i < s_files.count; ++i) {
        if (!in_list(list, s_files.names[i])) {
            set_in_list(list, s_files.names[i], false);
        }
    }
}

bool kj_cheats_list_all(kj_cheats_list *list) {
    char path[256];
    size_t length = 0;

    memset(list, 0, sizeof(*list));
    if (s_source.folder[0] == '\0') {
        return false;
    }
    snprintf(path, sizeof(path), "%s/cheats.txt", s_source.folder);
    char *text = read_config(path, CHEATS_MAX_FILE, &length);
    if (text != NULL) {
        kj_cheats_parse(text, length, list);
        free(text);
    }
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        if (!in_list(list, s_names[i])) {
            set_in_list(list, s_names[i], false);
        }
    }
    add_scripts(list);
    return true;
}

/* The SD card can't replace a file in one step, so the new one is complete
 * before the old one goes. */
static bool replace_file(const char *path, const char *text, size_t length) {
    char other[260];

    snprintf(other, sizeof(other), "%s.new", path);
    FILE *file = fopen(other, "wb");
    if (file == NULL) {
        return false;
    }
    const bool written = fwrite(text, 1, length, file) == length;
    if (fclose(file) != 0 || !written) {
        remove(other);
        return false;
    }
    remove(path);
    return rename(other, path) == 0;
}

static char *read_list(size_t *length) {
    char path[256];
    snprintf(path, sizeof(path), "%s/cheats.txt", s_source.folder);
    return read_config(path, CHEATS_EDIT_MAX_FILE, length);
}

typedef struct {
    const char *key;
    size_t key_n;
    const char *value;
    size_t value_n;
} config_entry;

/* Rewrites cheats.txt without comments, blank lines or duplicate keys, keeping
 * the last value for each key. Used only when an edit would pass the size the
 * game reads back, so a menu change is never silently discarded. */
static char *compact_list(const char *text, size_t length, size_t *out_length) {
    kj_keyvalue_reader reader;
    const char *key, *value;
    size_t key_n, value_n;
    config_entry *entries = calloc(length / 4 + 1, sizeof(*entries));
    if (entries == NULL) {
        return NULL;
    }
    size_t count = 0;
    kj_keyvalue_init(&reader, text, length);
    while (kj_keyvalue_next(&reader, &key, &key_n, &value, &value_n)) {
        size_t i = 0;
        while (i < count &&
               (entries[i].key_n != key_n || memcmp(entries[i].key, key, key_n) != 0)) {
            ++i;
        }
        if (i == count) {
            entries[count++] = (config_entry){key, key_n, value, value_n};
        } else {
            entries[i].value = value;
            entries[i].value_n = value_n;
        }
    }
    size_t room = 1;
    for (size_t i = 0; i < count; ++i) {
        const size_t line = entries[i].key_n + entries[i].value_n + 4;
        if (line > SIZE_MAX - room) {
            free(entries);
            return NULL;
        }
        room += line;
    }
    char *out = malloc(room);
    if (out != NULL) {
        size_t at = 0;
        for (size_t i = 0; i < count; ++i) {
            memcpy(out + at, entries[i].key, entries[i].key_n);
            at += entries[i].key_n;
            memcpy(out + at, " = ", 3);
            at += 3;
            memcpy(out + at, entries[i].value, entries[i].value_n);
            at += entries[i].value_n;
            out[at++] = '\n';
        }
        out[at] = '\0';
        *out_length = at;
    }
    free(entries);
    return out;
}

/* Takes over `text`, which may be NULL. */
static bool write_list(char *text, size_t length) {
    char path[256];

    snprintf(path, sizeof(path), "%s/cheats.txt", s_source.folder);
    if (text == NULL) {
        return false;
    }
    if (length > CHEATS_MAX_FILE) {
        size_t compact_n = 0;
        char *compact = compact_list(text, length, &compact_n);
        free(text);
        if (compact == NULL || compact_n > CHEATS_MAX_FILE) {
            free(compact);
            return false;
        }
        text = compact;
        length = compact_n;
    }
    const bool ok = replace_file(path, text, length);
    free(text);
    return ok;
}

static bool write_changes(const kj_cheats_list *changes) {
    size_t length = 0;
    char *text = read_list(&length);
    for (int i = 0; text != NULL && i < changes->count; ++i) {
        char *edited =
            kj_cheats_edit(text, length, changes->cheats[i].name, changes->cheats[i].on, &length);
        free(text);
        text = edited;
    }
    return write_list(text, length);
}

int kj_cheats_settings(const char *name, kj_setting out[KJ_SETTINGS_MAX]) {
    size_t length = 0, source_length = 0;
    int count = 0;

    char *source = read_script(s_source.folder, name, &source_length);
    char *list = source != NULL ? read_list(&length) : NULL;
    if (list != NULL) {
        count = kj_settings_read(name, source, source_length, list, length, out);
    }
    free(list);
    free(source);
    return count;
}

bool kj_cheats_write_settings(const char *name, const kj_setting *settings, int count) {
    size_t length = 0;
    char *text = read_list(&length);
    for (int i = 0; text != NULL && i < count; ++i) {
        char key[KJ_CHEAT_NAME_MAX + KJ_SETTING_NAME + 2], value[KJ_SETTING_VALUE];
        snprintf(key, sizeof(key), "%s.%s", name, settings[i].name);
        kj_setting_text(&settings[i], value);
        char *edited = kj_cheats_set_line(text, length, key, value, &length);
        free(text);
        text = edited;
    }
    const bool ok = write_list(text, length);
    if (!ok) {
        kj_log("[cheats] the settings can't be written to cheats.txt");
    }
    s_settings_waiting = s_settings_waiting || ok;
    return ok;
}

static uint8_t s_kept[KJ_STATE_BYTES];

/* Whether every change is to a built-in switch that no script replaces or
 * depends on. The scripts then run on as they are: starting them all again
 * reads each from the card, seconds in which the game stands still. */
static bool only_switches(const kj_cheats_list *changes) {
    if (s_settings_waiting || changes->count == 0) {
        return false;
    }
    for (int i = 0; i < changes->count; ++i) {
        const int index = kj_cheats_find_switch(changes->cheats[i].name);
        if (index < 0 || may_have_script(changes->cheats[i].name) ||
            kj_scripts_touched_switch(index)) {
            return false;
        }
    }
    return true;
}

bool kj_cheats_change(const kj_cheats_list *changes) {
    if (changes->count > 0 && !write_changes(changes)) {
        kj_log("[cheats] the changes can't be written to cheats.txt");
        return false;
    }
    if (only_switches(changes)) {
        for (int i = 0; i < changes->count; ++i) {
            const bool on = changes->cheats[i].on;
            kj_cheats_set_switch(kj_cheats_find_switch(changes->cheats[i].name), on);
            kj_log("[cheats] %s is %s", changes->cheats[i].name, on ? "on" : "off");
        }
        return true;
    }
    const size_t length = kj_scripts_keep(s_kept, sizeof(s_kept));
    kj_cheats_load(s_source.folder, s_source.game, s_source.seed);
    if (length > 0) {
        kj_scripts_restore(s_kept, length);
    } else if (s_save.known) {
        /* No script ran until now: what they knew is still on the card. */
        NitroPort_CheatStateLoad(s_save.key.trainer, s_save.key.counter, s_save.key.checksum);
    }
    return true;
}

/* ------------------------------------------------------ what scripts keep */

void NitroPort_CheatStateSave(unsigned int trainer, unsigned int counter, unsigned int checksum) {
    const kj_state_key key = {trainer, counter, checksum};
    const size_t length = kj_scripts_keep(s_kept, sizeof(s_kept));
    const uint8_t *before;
    size_t before_length;
    /* An empty record matters only when it takes the place of a fuller one. */
    if (length > 0 || kj_state_find(&key, &before, &before_length) != KJ_STATE_NONE) {
        kj_state_store(&key, s_kept, length);
    }
    s_save.key = key;
    s_save.known = true;
}

void NitroPort_CheatStateLoad(unsigned int trainer, unsigned int counter, unsigned int checksum) {
    const kj_state_key key = {trainer, counter, checksum};
    const uint8_t *bytes = NULL;
    size_t length = 0;
    const kj_state_match match = kj_state_find(&key, &bytes, &length);
    if (match == KJ_STATE_EARLIER) {
        kj_log("[cheats] this save was last written without them; using what they knew before");
    } else if (match == KJ_STATE_LATER) {
        kj_log("[cheats] this save is older than anything they remember; they start over");
    }
    kj_scripts_restore(bytes, length);
    s_save.key = key;
    s_save.known = true;
}

void NitroPort_CheatStateNew(void) {
    s_save.known = false;
    kj_scripts_restore(NULL, 0);
}
