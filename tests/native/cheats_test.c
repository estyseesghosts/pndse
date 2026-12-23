/* Native tests for the cheat switches' parser and file loading. */
#include "app/cheats.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define BIT(cheat) (UINT32_C(1) << NITRO_PORT_CHEAT_##cheat)

void kj_log(const char *fmt, ...) {
    (void)fmt;
}

static void check(const char *text, uint32_t on, unsigned rejected) {
    unsigned got = 99;
    assert(kj_cheats_parse(text, strlen(text), &got) == on);
    assert(got == rejected);
}

static void write_file(const char *path, const char *text, size_t repeat) {
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    for (size_t i = 0; i < repeat; ++i) {
        assert(fputs(text, file) >= 0);
    }
    assert(fclose(file) == 0);
}

int main(int argc, char **argv) {
    check("", 0, 0);
    check("# nothing on\n\n", 0, 0);
    check("fast_text = on\nset_mode = off\n", BIT(FAST_TEXT), 0);
    check("HM_Without_Move=ON # Fly\r\ntype_hints = on", BIT(HM_WITHOUT_MOVE) | BIT(TYPE_HINTS), 0);

    /* The last valid line wins, and a bad one changes nothing. */
    check("always_run = on\nalways_run = off\n", 0, 0);
    check("always_run = on\nalways_run = maybe\nno_such_cheat = on\n", BIT(ALWAYS_RUN), 2);
    check("fast_tex = on\nfast_text2 = on\n", 0, 2);
    assert(kj_cheats_parse("fast_text = on", 13, NULL) == 0); /* only "o" is inside */

    char path[512];
    assert(argc > 0);
    snprintf(path, sizeof(path), "%s.txt", argv[0]);
    remove(path);
    kj_cheats_load(path);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));
    write_file(path, "fast_heal = on\n", 1);
    kj_cheats_load(path);
    assert(NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_TEXT));
    write_file(path, "fast_heal = on\n", 400); /* longer than the limit */
    kj_cheats_load(path);
    assert(!NitroPort_Cheat(NITRO_PORT_CHEAT_FAST_HEAL));
    remove(path);

    puts("cheats: all tests passed");
    return 0;
}
