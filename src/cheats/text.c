/*
 * text.c: ASCII to the letter codes both games print. The codes are those of
 * the games' own character map, the same in Platinum, HeartGold and SoulSilver.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stddef.h>

enum {
    CODE_ZERO = 0x121,
    CODE_UPPER_A = 0x12B,
    CODE_LOWER_A = 0x145,
    CODE_QUESTION = 0x1AC,
    CODE_NEW_LINE = 0xE000,
    CODE_END = 0xFFFF,
};

static const struct {
    char letter;
    unsigned short code;
} k_marks[] = {
    {' ', 0x1DE}, {'!', 0x1AB},  {'?', CODE_QUESTION}, {',', 0x1AD}, {'.', 0x1AE},
    {'/', 0x1B1}, {'\'', 0x1B3}, {'(', 0x1B9},         {')', 0x1BA}, {'+', 0x1BD},
    {'-', 0x1BE}, {'*', 0x1BF},  {'#', 0x1C0},         {'=', 0x1C1}, {'&', 0x1C2},
    {':', 0x1C4}, {';', 0x1C5},  {'%', 0x1D2},         {'_', 0x1E9}, {'\n', CODE_NEW_LINE},
};

static unsigned short encode(char c) {
    if (c >= '0' && c <= '9') {
        return (unsigned short)(CODE_ZERO + (c - '0'));
    }
    if (c >= 'A' && c <= 'Z') {
        return (unsigned short)(CODE_UPPER_A + (c - 'A'));
    }
    if (c >= 'a' && c <= 'z') {
        return (unsigned short)(CODE_LOWER_A + (c - 'a'));
    }
    for (size_t i = 0; i < sizeof(k_marks) / sizeof(k_marks[0]); ++i) {
        if (k_marks[i].letter == c) {
            return k_marks[i].code;
        }
    }
    return CODE_QUESTION;
}

static char decode(unsigned short code) {
    /* Accented letters, from the first to the last of a kind. */
    static const struct {
        unsigned short first, last;
        char letter;
    } k_accents[] = {
        {0x15F, 0x164, 'A'}, {0x166, 0x166, 'C'}, {0x167, 0x16A, 'E'}, {0x16B, 0x16E, 'I'},
        {0x170, 0x170, 'N'}, {0x171, 0x175, 'O'}, {0x178, 0x17B, 'U'}, {0x17F, 0x184, 'a'},
        {0x186, 0x186, 'c'}, {0x187, 0x18A, 'e'}, {0x18B, 0x18E, 'i'}, {0x190, 0x190, 'n'},
        {0x191, 0x195, 'o'}, {0x198, 0x19B, 'u'},
    };

    if (code >= CODE_ZERO && code < CODE_ZERO + 10) {
        return (char)('0' + (code - CODE_ZERO));
    }
    if (code >= CODE_UPPER_A && code < CODE_UPPER_A + 26) {
        return (char)('A' + (code - CODE_UPPER_A));
    }
    if (code >= CODE_LOWER_A && code < CODE_LOWER_A + 26) {
        return (char)('a' + (code - CODE_LOWER_A));
    }
    for (size_t i = 0; i < sizeof(k_marks) / sizeof(k_marks[0]); ++i) {
        if (k_marks[i].code == code) {
            return k_marks[i].letter;
        }
    }
    for (size_t i = 0; i < sizeof(k_accents) / sizeof(k_accents[0]); ++i) {
        if (code >= k_accents[i].first && code <= k_accents[i].last) {
            return k_accents[i].letter;
        }
    }
    return '?';
}

void NitroPort_DecodeText(const unsigned short *text, char *out, int size) {
    int n = 0;
    while (n < size - 1 && text[n] != CODE_END) {
        out[n] = decode(text[n]);
        ++n;
    }
    out[n] = '\0';
}

void NitroPort_EncodeText(const char *text, unsigned short *out, int size) {
    int n = 0;
    while (n < size - 1 && text[n] != '\0') {
        out[n] = encode(text[n]);
        ++n;
    }
    out[n] = CODE_END;
}
