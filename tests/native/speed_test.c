/* Native tests for fast-forward: which V-blanks wait, and which buttons count. */
#include "app/speed.h"
#include "compat/nitro/include/nitro_port_cheats.h"

#include <assert.h>
#include <stdio.h>

enum { B = 0x0002, UP = 0x0040, R = 0x0100, L = 0x0200 };

static unsigned s_on;

void kj_log(const char *fmt, ...) {
    (void)fmt;
}

int NitroPort_Cheat(NitroPortCheat cheat) {
    return (s_on >> cheat) & 1u;
}

static int waits_in(int vblanks) {
    int count = 0;
    while (vblanks-- > 0) {
        count += kj_speed_waits();
    }
    return count;
}

static void press_both(void) {
    assert(kj_speed_buttons(L) == L);
    assert(kj_speed_buttons(L | R | UP) == UP);
    assert(kj_speed_buttons(R) == 0); /* one let go before the other */
    assert(kj_speed_buttons(0) == 0);
}

int main(void) {
    /* Off, L and R are only buttons. */
    assert(kj_speed_buttons(L | R) == (L | R));
    assert(kj_speed_now() == 1 && waits_in(8) == 8);
    kj_speed_buttons(0);

    s_on = 1u << NITRO_PORT_CHEAT_FAST_FORWARD;
    press_both();
    assert(kj_speed_now() == 2 && waits_in(8) == 4);
    press_both();
    assert(kj_speed_now() == 4 && waits_in(8) == 2);
    press_both();
    assert(kj_speed_now() == 1 && waits_in(8) == 8);
    press_both();
    s_on = 0; /* turned off in the menu */
    kj_speed_buttons(0);
    assert(kj_speed_now() == 1);

    /* Scenes hurry only while they say they run and B is down. */
    s_on = 1u << NITRO_PORT_CHEAT_SKIP_SCENES;
    assert(kj_speed_buttons(B) == B && kj_speed_now() == 1);
    NitroPort_SceneRuns();
    assert(kj_speed_now() == 4);
    kj_speed_buttons(0);
    assert(kj_speed_now() == 1);
    for (int i = 0; i < 4; ++i) {
        kj_speed_buttons(B);
    }
    assert(kj_speed_now() == 1);
    puts("speed: all tests passed");
    return 0;
}
