/* Ported and extended from unowa-pndse/tests/host/cheats_text_test.c.
 *
 * Unowa uses Black's Unicode-like letter codes; pndse uses the Gen IV codes.
 * Compile with -DKJ_TEXT_GEN5 and link unowa's kj_text_unowa.c to run the
 * original Gen V cases; the default build tests pndse's cheats/text.c with the
 * equivalent Gen IV cases.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <string.h>

#ifdef KJ_TEXT_GEN5
#define CODE_ZERO 0x39u
#define CODE_UPPER_A 0x41u
#define CODE_LOWER_A 0x61u
#define CODE_QUESTION '?'
#define CODE_NEW_LINE 0xFFFEu
#define CODE_APOSTROPHE 0x2019u
#define CODE_END 0xFFFFu
#else
#define CODE_ZERO 0x121u
#define CODE_UPPER_A 0x12Bu
#define CODE_LOWER_A 0x145u
#define CODE_QUESTION 0x1ACu
#define CODE_NEW_LINE 0xE000u
#define CODE_APOSTROPHE 0x1B3u
#define CODE_END 0xFFFFu
#endif

int main(void) {
    unsigned short codes[8];
    char text[8];

    NitroPort_EncodeText("Aa9?\n~", codes, 8);
#ifdef KJ_TEXT_GEN5
    assert(codes[0] == 0x41 && codes[1] == 0x61 && codes[2] == 0x39 && codes[3] == 0x3F);
    assert(codes[4] == 0xFFFE && codes[5] == 0x7E && codes[6] == 0xFFFF);
    NitroPort_DecodeText(codes, text, sizeof(text));
    assert(strcmp(text, "Aa9?\n~") == 0);
#else
    assert(codes[0] == CODE_UPPER_A && codes[1] == CODE_LOWER_A);
    assert(codes[2] == CODE_ZERO + 9 && codes[3] == CODE_QUESTION);
    assert(codes[4] == CODE_NEW_LINE && codes[5] == CODE_QUESTION && codes[6] == CODE_END);
    NitroPort_DecodeText(codes, text, sizeof(text));
    assert(strcmp(text, "Aa9?\n?") == 0);
#endif

    NitroPort_EncodeText("d'\x01", codes, 8);
    assert(codes[0] == CODE_LOWER_A + 3 && codes[1] == CODE_APOSTROPHE &&
           codes[2] == CODE_QUESTION && codes[3] == CODE_END);

    NitroPort_EncodeText("too long", codes, 4); /* cut, with its end mark */
    assert(codes[2] == CODE_LOWER_A + 14 && codes[3] == CODE_END);
    NitroPort_EncodeText("x", codes, 1);
    assert(codes[0] == CODE_END);

#ifdef KJ_TEXT_GEN5
    const unsigned short accents[] = {0xC9, 0xE9, 0xF1, 0x246D, 0xFFFF};
    NitroPort_DecodeText(accents, text, sizeof(text));
    assert(strcmp(text, "Een?") == 0);
#else
    const unsigned short accents[] = {0x160, 0x168, 0x170, 0x246D, 0xFFFF};
    NitroPort_DecodeText(accents, text, sizeof(text));
    assert(strcmp(text, "AEN?") == 0);
#endif

    /* Decode stops at the end mark and never writes past size - 1. */
    unsigned short pair[] = {CODE_LOWER_A + 3, CODE_END};
    memset(text, 'Z', sizeof(text));
    NitroPort_DecodeText(pair, text, 2);
    assert(strcmp(text, "d") == 0 && text[2] == 'Z');
    return 0;
}
