/*
 * settings.h: the settings a cheat script says it has.
 *
 * A script lists them in its first comments, so they can be read without
 * running it:
 *
 *     --@ group = Challenge
 *     --@ limit = 50; 1 to 100; Level
 *     --@ percent = 200; 0 to 1000 by 10; Exp. Points %
 *     --@ allies = off; on or off; Partners too
 *     --@ sky = clear; clear, rain, snow; Sky
 *     --@ first = 133; species; First
 *
 * That is a name, its usual value, what it may be, and what menus call it. A
 * line that says anything else is left out. Johjoh reads the same lines.
 *
 * Independent of libctru, so tests/native compiles it directly.
 */

#ifndef KJ_CHEATS_SETTINGS_H
#define KJ_CHEATS_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

#define KJ_SETTINGS_MAX 8 /* the most one script can have */
#define KJ_SETTING_NAME 16
#define KJ_SETTING_LABEL 24
#define KJ_SETTING_VALUE 24
#define KJ_SETTING_CHOICES 128
#define KJ_SETTING_HIGHEST 99999

typedef enum {
    KJ_SETTING_SWITCH, /* off or on, 0 or 1 */
    KJ_SETTING_NUMBER,
    KJ_SETTING_SPECIES, /* a number that has a name */
    KJ_SETTING_CHOICE,  /* one of several words, counted from 0 */
} kj_setting_kind;

typedef struct {
    char name[KJ_SETTING_NAME];
    char label[KJ_SETTING_LABEL];
    kj_setting_kind kind;
    int low, high;                    /* both allowed */
    int step;                         /* for the arrows, and any number between is allowed */
    char choices[KJ_SETTING_CHOICES]; /* "clear, rain, snow" */
    int value;
    /* What cheats.txt says when that is not one of the choices, and else "".
     * It stays until the value changes. */
    char other[KJ_SETTING_VALUE];
} kj_setting;

/* Reads the settings of the script `name` from its `source`, with the values
 * that the text of cheats.txt gives them. Returns how many there are. */
int kj_settings_read(const char *name, const char *source, size_t length, const char *list,
                     size_t list_length, kj_setting out[KJ_SETTINGS_MAX]);

/* The value as cheats.txt has it. */
void kj_setting_text(const kj_setting *setting, char out[KJ_SETTING_VALUE]);

/* One step up or down: around the ends of a list, and up to those of a range. */
void kj_setting_step(kj_setting *setting, int by);

/* How many digits the highest value has. 0 when it is no number. */
int kj_setting_digits(const kj_setting *setting);

/* Changes one digit, `place` 0 for the ones, and stays in the range. */
void kj_setting_turn_digit(kj_setting *setting, int place, int by);

#endif
