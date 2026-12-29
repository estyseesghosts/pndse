/* Which screen a frame shows when several applications run in it. */
#include "kj_layouts.h"
#include "kj_port.h"
#include "kj_screen.h"

#include <nitro_port_app.h>

#include <assert.h>
#include <stdio.h>

static const char field, battle, naming;
static int layouts;

void NitroPort_Log(const char *format, ...) {
    (void)format;
}

uint32_t kj_port_classify_screen(const void *init) {
    return init == &field ? KJ_SCREEN_FIELD : init == &battle ? KJ_SCREEN_BATTLE : KJ_SCREEN_NAMING;
}

void kj_layouts_for(uint32_t screen_id, kj_screen_state *state) {
    (void)state;
    assert(screen_id < KJ_SCREEN_COUNT);
    ++layouts;
}

static void run(const void *outer, const void *inner) {
    NitroPort_AppEnter(outer);
    if (inner != NULL) {
        NitroPort_AppEnter(inner);
        NitroPort_AppLeave();
    }
    NitroPort_AppLeave();
}

static void check(uint32_t screen, uint32_t depth, uint32_t generation) {
    kj_screen_state state;
    kj_screen_snapshot(&state);
    assert(state.screen_id == screen && state.depth == depth);
    assert(state.generation == generation && layouts == (int)generation);
}

int main(void) {
    check(0, 0, 0);
    run(&field, NULL);
    check(KJ_SCREEN_FIELD, 0, 1);
    run(&field, &battle);
    check(KJ_SCREEN_BATTLE, 1, 2);
    check(KJ_SCREEN_BATTLE, 1, 2); /* a picture without a game frame */

    /* Naming what was just caught: both run in every frame. The last one is
     * on display, with one layout for as long as that lasts. */
    for (int frame = 0; frame < 300; ++frame) {
        run(&field, &battle);
        run(&naming, NULL);
        check(KJ_SCREEN_NAMING, 0, 3);
    }
    run(&field, &battle);
    check(KJ_SCREEN_BATTLE, 1, 4);
    puts("screen_test: PASS");
    return 0;
}
