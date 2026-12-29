/*
 * kj_screen.c: which application the game is showing (issue #15).
 *
 * Every screen of these games runs as an application (Init / Main / Exit)
 * under the game's own manager. The patched manager reports each run; a
 * child application runs inside its parent's Main, so the deepest run of a
 * frame is the screen on display. When that changes, the screen gets a new
 * stable ID (the port's kj_port_classify_screen) and a new layout
 * generation. A frame can have several outermost runs: naming a caught
 * Pokemon runs beside the battle. The last one before the picture counts, and
 * only once, so such frames don't start a new layout every time.
 *
 * Display only: nothing here touches game state or the save. A reset
 * restarts the program, which clears this state.
 */

#include "kj_screen.h"

#include <nitro.h>
#include <nitro_port.h>
#include <nitro_port_app.h>
#include <stddef.h>
#include <stdint.h>

#include "kj_bridge.h"
#include "kj_layouts.h"
#include "kj_port.h"

static const char *const NAMES[KJ_SCREEN_COUNT] = KJ_SCREEN_NAMES_INIT;

static int s_depth;
static int s_deepest_at = -1;
static const void *s_deepest;
static const void *s_finished; /* the deepest of the last outermost run */
static uint32_t s_finished_depth;
static const void *s_shown;
static kj_screen_state s_state;

void NitroPort_AppEnter(const void *init) {
    if (s_depth == 0) {
        s_deepest = NULL;
        s_deepest_at = -1;
    }
    if (s_depth > s_deepest_at) {
        s_deepest_at = s_depth;
        s_deepest = init;
    }
    ++s_depth;
}

void NitroPort_AppLeave(void) {
    if (s_depth > 0) {
        --s_depth;
    }
    if (s_depth == 0) {
        s_finished = s_deepest;
        s_finished_depth = (uint32_t)(s_deepest_at < 0 ? 0 : s_deepest_at);
    }
}

static void show_finished(void) {
    if (s_finished == s_shown) {
        return;
    }
    s_shown = s_finished;
    const uint32_t id = kj_port_classify_screen(s_shown);
    s_state.screen_id = id;
    s_state.depth = s_finished_depth;
    kj_layouts_for(id, &s_state);
    ++s_state.generation;
    NitroPort_Log("[screen] %s (depth %lu, init %p, generation %lu, layout rows A %lu B %lu)",
                  NAMES[id], (unsigned long)s_state.depth, s_shown,
                  (unsigned long)s_state.generation, (unsigned long)s_state.row_count[0],
                  (unsigned long)s_state.row_count[1]);
}

void kj_screen_snapshot(kj_screen_state *out) {
    show_finished();
    *out = s_state;
}
