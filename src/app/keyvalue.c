/*
 * keyvalue.c: the `key = value` text of the SD-card settings files.
 *
 * Independent of libctru, so tests/native compiles it directly.
 */

#include "app/keyvalue.h"

#include <ctype.h>

static char lower_ascii(char c) {
    return (char)tolower((unsigned char)c);
}

static size_t trim_right(const char *s, size_t n) {
    while (n != 0 && isspace((unsigned char)s[n - 1])) {
        --n;
    }
    return n;
}

bool kj_keyvalue_equals(const char *a, size_t an, const char *b) {
    size_t i = 0;
    for (; i < an && b[i] != '\0'; ++i) {
        if (lower_ascii(a[i]) != lower_ascii(b[i])) {
            return false;
        }
    }
    return i == an && b[i] == '\0';
}

void kj_keyvalue_init(kj_keyvalue_reader *r, const char *text, size_t length) {
    r->text = text;
    r->length = length;
    r->pos = 0;
}

bool kj_keyvalue_next(kj_keyvalue_reader *r, const char **key, size_t *key_n, const char **value,
                      size_t *value_n) {
    while (r->pos < r->length) {
        size_t end = r->pos;
        while (end < r->length && r->text[end] != '\n') {
            ++end;
        }
        size_t beg = r->pos;
        size_t n = trim_right(r->text + beg, end - beg); /* drops CR of CRLF */
        while (n != 0 && isspace((unsigned char)r->text[beg])) {
            ++beg;
            --n;
        }
        n = trim_right(r->text + beg, n);
        r->pos = end + 1; /* also correct for an unterminated final line */

        if (n == 0 || r->text[beg] == '#') {
            continue;
        }
        /* Inline comments are accepted as well as whole-line comments. */
        for (size_t i = 0; i < n; ++i) {
            if (r->text[beg + i] == '#') {
                n = trim_right(r->text + beg, i);
                break;
            }
        }
        if (n == 0) {
            continue;
        }
        size_t eq = 0;
        while (eq < n && r->text[beg + eq] != '=') {
            ++eq;
        }
        if (eq == n) {
            continue; /* not a key/value line */
        }
        const char *k = r->text + beg;
        size_t kn = trim_right(k, eq);
        while (kn != 0 && isspace((unsigned char)*k)) {
            ++k;
            --kn;
        }
        const char *v = r->text + beg + eq + 1;
        size_t vn = n - eq - 1;
        while (vn != 0 && isspace((unsigned char)*v)) {
            ++v;
            --vn;
        }
        vn = trim_right(v, vn);
        *key = k;
        *key_n = kn;
        *value = v;
        *value_n = vn;
        return true;
    }
    return false;
}
