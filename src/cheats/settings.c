/*
 * settings.c: reads the settings that cheat scripts say they have, and changes
 * their values.
 */

#include "cheats/settings.h"

#include "app/keyvalue.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARK "--@"
/* Gen IV's, unless the build names its game's own. */
#ifndef KJ_LAST_SPECIES
#define KJ_LAST_SPECIES 493
#endif

typedef struct {
    const char *at;
    size_t length;
} span;

static span trim(span text) {
    while (text.length > 0 && isspace((unsigned char)text.at[0])) {
        ++text.at;
        --text.length;
    }
    while (text.length > 0 && isspace((unsigned char)text.at[text.length - 1])) {
        --text.length;
    }
    return text;
}

/* Takes the part of `rest` before `mark`, or all of it, off its front. */
static span take_until(span *rest, char mark) {
    const char *end = rest->length > 0 ? memchr(rest->at, mark, rest->length) : NULL;
    span part = *rest;
    if (end == NULL) {
        rest->at += rest->length;
        rest->length = 0;
    } else {
        part.length = (size_t)(end - rest->at);
        rest->at = end + 1;
        rest->length -= part.length + 1;
    }
    return trim(part);
}

static bool copy(span from, char *out, size_t size) {
    if (from.length == 0 || from.length >= size) {
        return false;
    }
    memcpy(out, from.at, from.length);
    out[from.length] = '\0';
    return true;
}

static bool read_number(span text, int *out) {
    char digits[8];
    if (!copy(text, digits, sizeof(digits)) || strspn(digits, "0123456789") != text.length) {
        return false;
    }
    *out = atoi(digits);
    return *out <= KJ_SETTING_HIGHEST;
}

/* Finds a word in the choices. False when `index` is past the last one. */
static bool choice_at(const kj_setting *setting, int index, span *out) {
    span rest = {setting->choices, strlen(setting->choices)};
    while (rest.length > 0) {
        *out = take_until(&rest, ',');
        if (index-- == 0) {
            return true;
        }
    }
    return false;
}

static bool read_value(kj_setting *setting, span text) {
    char word[KJ_SETTING_VALUE];
    span choice;

    switch (setting->kind) {
    case KJ_SETTING_SWITCH:
        if (!kj_keyvalue_equals(text.at, text.length, "on") &&
            !kj_keyvalue_equals(text.at, text.length, "off")) {
            return false;
        }
        setting->value = kj_keyvalue_equals(text.at, text.length, "on");
        return true;
    case KJ_SETTING_NUMBER:
    case KJ_SETTING_SPECIES:
        return read_number(text, &setting->value);
    case KJ_SETTING_CHOICE:
        break;
    }
    if (!copy(text, word, sizeof(word))) {
        return false;
    }
    for (int i = 0; choice_at(setting, i, &choice); ++i) {
        if (kj_keyvalue_equals(choice.at, choice.length, word)) {
            setting->value = i;
            return true;
        }
    }
    return false;
}

/* "1 to 100" or "0 to 1000 by 10" */
static bool read_range(kj_setting *setting, span text) {
    char words[40], end;

    setting->step = 1;
    if (!copy(text, words, sizeof(words))) {
        return false;
    }
    const int found =
        sscanf(words, "%5d to %5d by %5d%c", &setting->low, &setting->high, &setting->step, &end);
    return (found == 2 || found == 3) && setting->low >= 0 && setting->low < setting->high &&
           setting->step > 0;
}

static bool read_kind(kj_setting *setting, span text) {
    if (kj_keyvalue_equals(text.at, text.length, "on or off")) {
        setting->kind = KJ_SETTING_SWITCH;
        setting->high = 1;
        return true;
    }
    if (kj_keyvalue_equals(text.at, text.length, "species")) {
        setting->kind = KJ_SETTING_SPECIES;
        setting->low = setting->step = 1;
        setting->high = KJ_LAST_SPECIES;
        return true;
    }
    if (text.length > 0 && memchr(text.at, ',', text.length) != NULL) {
        span choice;
        char word[KJ_SETTING_VALUE];
        setting->kind = KJ_SETTING_CHOICE;
        if (!copy(text, setting->choices, sizeof(setting->choices))) {
            return false;
        }
        int count = 0;
        for (; choice_at(setting, count, &choice); ++count) {
            if (!copy(choice, word, sizeof(word))) {
                return false;
            }
        }
        setting->high = count - 1;
        return true;
    }
    setting->kind = KJ_SETTING_NUMBER;
    return read_range(setting, text);
}

/* Reads "limit = 50; 1 to 100; Level". */
static bool read_line(span line, kj_setting *out) {
    memset(out, 0, sizeof(*out));
    const span name = take_until(&line, '=');
    const span usual = take_until(&line, ';');
    const span kind = take_until(&line, ';');
    return copy(name, out->name, sizeof(out->name)) && read_kind(out, kind) &&
           read_value(out, usual) && out->value >= out->low && out->value <= out->high &&
           copy(trim(line), out->label, sizeof(out->label));
}

static void read_list(const char *name, const char *list, size_t length, kj_setting *setting) {
    const size_t name_length = strlen(name);
    const size_t key_length = name_length + 1 + strlen(setting->name);
    const char *key, *value;
    size_t key_n, value_n;
    kj_keyvalue_reader reader;
    span found = {NULL, 0};

    /* The last line counts, as it does for the script. */
    kj_keyvalue_init(&reader, list, length);
    while (kj_keyvalue_next(&reader, &key, &key_n, &value, &value_n)) {
        if (key_n == key_length && key[name_length] == '.' &&
            kj_keyvalue_equals(key, name_length, name) &&
            memcmp(key + name_length + 1, setting->name, strlen(setting->name)) == 0) {
            found = (span){value, value_n};
        }
    }
    if (found.at != NULL && !read_value(setting, found)) {
        snprintf(setting->other, sizeof(setting->other), "%.*s", (int)found.length, found.at);
    }
}

int kj_settings_read(const char *name, const char *source, size_t length, const char *list,
                     size_t list_length, kj_setting out[KJ_SETTINGS_MAX]) {
    span rest = {source, length};
    int count = 0;

    while (count < KJ_SETTINGS_MAX && rest.length >= 2 && memcmp(rest.at, "--", 2) == 0) {
        span line = take_until(&rest, '\n');
        if (line.length <= strlen(MARK) || memcmp(line.at, MARK, strlen(MARK)) != 0) {
            continue;
        }
        line.at += strlen(MARK);
        line.length -= strlen(MARK);
        if (read_line(line, &out[count])) {
            read_list(name, list, list_length, &out[count]);
            ++count;
        }
    }
    return count;
}

void kj_setting_text(const kj_setting *setting, char out[KJ_SETTING_VALUE]) {
    span choice;

    if (setting->other[0] != '\0') {
        snprintf(out, KJ_SETTING_VALUE, "%s", setting->other);
    } else if (setting->kind == KJ_SETTING_SWITCH) {
        snprintf(out, KJ_SETTING_VALUE, "%s", setting->value != 0 ? "on" : "off");
    } else if (setting->kind == KJ_SETTING_CHOICE && choice_at(setting, setting->value, &choice)) {
        snprintf(out, KJ_SETTING_VALUE, "%.*s", (int)choice.length, choice.at);
    } else {
        snprintf(out, KJ_SETTING_VALUE, "%d", setting->value);
    }
}

static int clamp(const kj_setting *setting, int value) {
    return value < setting->low ? setting->low : value > setting->high ? setting->high : value;
}

void kj_setting_step(kj_setting *setting, int by) {
    setting->other[0] = '\0';
    if (setting->kind == KJ_SETTING_SWITCH || setting->kind == KJ_SETTING_CHOICE) {
        const int count = setting->high + 1;
        setting->value = (setting->value + by + count) % count;
        return;
    }
    /* Onto the round numbers: 1, 10, 20 and so on. */
    const int step = setting->step;
    const int below = setting->value / step * step;
    const int start = by < 0 && below != setting->value ? below + step : below;
    setting->value = clamp(setting, start + by * step);
}

int kj_setting_digits(const kj_setting *setting) {
    int digits = 0;
    if (setting->kind == KJ_SETTING_NUMBER || setting->kind == KJ_SETTING_SPECIES) {
        for (int rest = setting->high; rest > 0; rest /= 10) {
            ++digits;
        }
    }
    return digits;
}

void kj_setting_turn_digit(kj_setting *setting, int place, int by) {
    int unit = 1;
    while (place-- > 0) {
        unit *= 10;
    }
    const int digit = setting->value / unit % 10;
    setting->other[0] = '\0';
    setting->value = clamp(setting, setting->value + ((digit + by + 10) % 10 - digit) * unit);
}
