#ifndef KJ_APP_KEYVALUE_H
#define KJ_APP_KEYVALUE_H

#include <stdbool.h>
#include <stddef.h>

/* Reads `key = value` lines. Blank lines, `#` comments and lines without an
 * '=' are skipped. The text is borrowed and need not be NUL terminated. */
typedef struct {
    const char *text;
    size_t length;
    size_t pos;
} kj_keyvalue_reader;

void kj_keyvalue_init(kj_keyvalue_reader *r, const char *text, size_t length);

/* The next pair, trimmed, as spans inside the text. False at the end. */
bool kj_keyvalue_next(kj_keyvalue_reader *r, const char **key, size_t *key_n, const char **value,
                      size_t *value_n);

/* Whether the span `a` of `an` bytes is the string `b`, ignoring case. */
bool kj_keyvalue_equals(const char *a, size_t an, const char *b);

#endif
