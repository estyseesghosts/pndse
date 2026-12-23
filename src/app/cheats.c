/*
 * cheats.c: the list of cheats to turn on, read from the SD card at startup.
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHEATS_MAX_FILE 4096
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
};

_Static_assert(NITRO_PORT_CHEAT_COUNT <= 32, "the switches are kept in one 32-bit word");
_Static_assert(KJ_CHEATS_MAX <= KJ_SCRIPTS_MAX && KJ_CHEAT_NAME_MAX <= KJ_SCRIPT_NAME_MAX,
               "every cheat in the list may be a script");

static uint32_t s_on;
static bool s_paused;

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

void kj_cheats_load(const char *folder, const char *game, uint32_t seed) {
    char path[256];
    size_t length = 0;

    s_on = 0;
    kj_scripts_close();
    kj_state_close();
    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    char *text = read_file(path, CHEATS_MAX_FILE, &length);
    if (text == NULL) {
        return;
    }

    kj_cheats_list list;
    bool scripts_open = false;
    kj_cheats_parse(text, length, &list);
    for (int i = 0; i < list.count; ++i) {
        const char *name = list.cheats[i].name;
        if (!list.cheats[i].on) {
            continue;
        }
        size_t source_length = 0;
        snprintf(path, sizeof(path), "%s/%s.lua", folder, name);
        char *source = read_file(path, SCRIPT_MAX_FILE, &source_length);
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

void NitroPort_CheatStateSave(unsigned int trainer, unsigned int counter, unsigned int checksum) {
    static uint8_t bytes[KJ_STATE_BYTES];
    const kj_state_key key = {trainer, counter, checksum};
    const size_t length = kj_scripts_keep(bytes, sizeof(bytes));
    const uint8_t *before;
    size_t before_length;
    /* An empty record matters only when it takes the place of a fuller one. */
    if (length > 0 || kj_state_find(&key, &before, &before_length) != KJ_STATE_NONE) {
        kj_state_store(&key, bytes, length);
    }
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
}

void NitroPort_CheatStateNew(void) {
    kj_scripts_restore(NULL, 0);
}
