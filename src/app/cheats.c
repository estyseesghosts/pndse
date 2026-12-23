/*
 * cheats.c: the cheat switches, read from the SD card at startup.
 *
 *   sdmc:/3ds/<port>/cheats/cheats.txt
 *       hm_without_move = on
 *       fast_text = off
 *
 * The parser is independent of libctru, so tests/native compiles it directly.
 */

#include "app/cheats.h"

#include "app/keyvalue.h"
#include "compat/nitro/include/nitro_port_cheats.h"
#include "diagnostics/log.h"

#include <stdio.h>

#define CHEATS_MAX_FILE 4096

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

static uint32_t s_on;

static int find_cheat(const char *key, size_t key_n) {
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        if (kj_keyvalue_equals(key, key_n, s_names[i])) {
            return i;
        }
    }
    return -1;
}

uint32_t kj_cheats_parse(const char *text, size_t length, unsigned *rejected) {
    uint32_t on = 0;
    unsigned bad = 0;
    kj_keyvalue_reader reader;
    const char *key, *value;
    size_t key_n, value_n;

    kj_keyvalue_init(&reader, text, length);
    while (kj_keyvalue_next(&reader, &key, &key_n, &value, &value_n)) {
        const int cheat = find_cheat(key, key_n);
        const bool turn_on = kj_keyvalue_equals(value, value_n, "on");

        if (cheat < 0 || (!turn_on && !kj_keyvalue_equals(value, value_n, "off"))) {
            kj_log("[cheats] line ignored: %.*s = %.*s", (int)key_n, key, (int)value_n, value);
            ++bad;
            continue;
        }
        if (turn_on) {
            on |= UINT32_C(1) << cheat;
        } else {
            on &= ~(UINT32_C(1) << cheat);
        }
    }
    if (rejected != NULL) {
        *rejected = bad;
    }
    return on;
}

void kj_cheats_load(const char *path) {
    char text[CHEATS_MAX_FILE + 1];

    s_on = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return;
    }
    const size_t length = fread(text, 1, sizeof(text), file);
    const bool failed = ferror(file) != 0;
    fclose(file);
    if (failed || length > CHEATS_MAX_FILE) {
        kj_log("[cheats] %s: %s, all cheats off", path, failed ? "read error" : "file too long");
        return;
    }

    s_on = kj_cheats_parse(text, length, NULL);
    for (int i = 0; i < NITRO_PORT_CHEAT_COUNT; ++i) {
        if (NitroPort_Cheat((NitroPortCheat)i)) {
            kj_log("[cheats] %s is on", s_names[i]);
        }
    }
}

int NitroPort_Cheat(NitroPortCheat cheat) {
    return (int)((s_on >> cheat) & 1u);
}
