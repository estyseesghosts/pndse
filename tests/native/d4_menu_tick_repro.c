/*
 * d4_menu_tick_repro.c: A3#12 reproduction for D4 (pause game ticks while the
 * cheats menu is open), plus the stopping-point proof.
 *
 * Links the real src/cheats/menu.c and the real cheats engine, and models the
 * game's NitroMain loop at the seam OS_Halt -> NitroPort_Halt ->
 * NitroPort_OnFrame (input + publish) + StartVBlank (V-blank IRQ) ->
 * mainTaskQueue (the port menu's field task, kj_menu_*.c).
 *
 * The first run shows today's defect: the menu opens, and delivered game ticks
 * keep coming while it is open. The second run simulates gating tick delivery
 * on menu-open: ticks stop, and the menu's own rendering and input stop with
 * them, because the menu is a task inside that same game loop. The third run
 * models the locked route for the coming port waves: the loop stays alive, the
 * port gates its field/simulation tasks on NitroPort_MenuIsOpen(), and the
 * menu's own drawing and key polls keep running.
 */

#include "app/cheats.h"
#include "cheats_game.h"
#include "compat/nitro/include/nitro_port.h"
#include "compat/nitro/include/nitro_port_menu.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Mirrors the engine's existing s_menu lifetime (menu.c): set by MenuOpen,
 * cleared by MenuClose. The game's field_menu task tracks the same span. */
static bool s_menu_open;
static unsigned s_input_deliveries; /* NitroPort_OnFrame -> NitroPort_SetButtons */
static unsigned s_vblank_irqs;      /* NitroPort_Halt -> StartVBlank */
static unsigned s_field_ticks;      /* port field/simulation tasks */
static unsigned s_menu_draws;       /* kj_menu_*.c menu_task: draw() */
static unsigned s_menu_key_polls;   /* kj_menu_*.c menu_task: pressed_answer() */

/* The pretend game's answers to NitroPort_Game* queries (as in cheats_menu_test.c). */
static const int k_items[] = {450, 0};

int NitroPort_GameUsableItem(int index) {
    return k_items[index];
}

int NitroPort_GameMonDetails(int slot, NitroPortMonDetails *out) {
    (void)slot;
    memset(out, 0, sizeof(*out));
    return 1;
}

void NitroPort_GameMonMoveName(int slot, int move, unsigned short *out, int size) {
    (void)slot;
    (void)move;
    NitroPort_EncodeText("Tackle", out, size);
}

void NitroPort_GameSetMonNature(int slot, int nature, int which) {
    (void)slot;
    (void)nature;
    (void)which;
}

void NitroPort_GameForgetMove(int slot, int move) {
    (void)slot;
    (void)move;
}

int NitroPort_GameBoxesAllowed(void) {
    return 0;
}

int NitroPort_BackupMake(void) {
    return 0;
}

int NitroPort_BackupCount(void) {
    return 0;
}

void NitroPort_BackupName(int index, char *out, int size) {
    (void)index;
    snprintf(out, (size_t)size, "none");
}

int NitroPort_BackupIsAutomatic(int index) {
    (void)index;
    return 0;
}

int NitroPort_BackupPutBack(int index) {
    (void)index;
    return 0;
}

/* The frame bridge's input delivery, called from NitroPort_OnFrame. */
void NitroPort_SetButtons(u16 held, BOOL lidClosed) {
    (void)held;
    (void)lidClosed;
    ++s_input_deliveries;
}

void NitroPort_SetTouch(BOOL down, u16 x, u16 y) {
    (void)down;
    (void)x;
    (void)y;
}

static void draw_menu(void) {
    unsigned short title[NITRO_PORT_MENU_TEXT];
    NitroPortMenuRow row;

    NitroPort_MenuTitle(title);
    assert(title[0] != 0);
    for (int i = 0; i < NITRO_PORT_MENU_ROWS && NitroPort_MenuRow(i, &row); ++i) {
        assert(row.left[0] != 0);
    }
    ++s_menu_draws;
}

static void poll_menu_keys(void) {
    ++s_menu_key_polls;
    /* One left/right cursor step, as the game's pressed_answer() would. */
    (void)NitroPort_MenuPress(NITRO_PORT_MENU_KEY_DOWN);
}

/* One game tick delivered to NitroMain, with an optional gate on menu-open. */
static void deliver_tick(bool gate_on_menu_open) {
    if (gate_on_menu_open && s_menu_open) {
        return;
    }
    /* NitroPort_OnFrame: sample 3DS input and publish the DS display state. */
    NitroPort_SetButtons(0, 0);
    /* StartVBlank: raise the V-blank IRQ that wakes OS_WaitIrq in NitroMain. */
    ++s_vblank_irqs;
    /* The game's main loop runs its tasks, including the port menu's task. */
    if (s_menu_open) {
        draw_menu();
        poll_menu_keys();
    }
}

/* Model for the port waves, not an engine change: frame delivery and the
 * port menu's task keep running; the port gates only its field/simulation work
 * on the engine's read-only NitroPort_MenuIsOpen() query. */
static void deliver_tick_port_waves(void) {
    const bool menu_open = NitroPort_MenuIsOpen() != 0;

    if (!menu_open) {
        NitroPort_SetButtons(0, 0);
        ++s_field_ticks;
    }
    ++s_vblank_irqs;
    if (menu_open) {
        draw_menu();
        poll_menu_keys();
    }
}

static void reset_counters(void) {
    s_input_deliveries = s_vblank_irqs = s_field_ticks = s_menu_draws = s_menu_key_polls = 0;
}

int main(void) {
    char folder[] = "d4-menu-tick-repro-XXXXXX";
    char path[512], cheats[] = "menu = on\n";
    FILE *file;

    assert(mkdtemp(folder) != NULL);
    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(cheats, 1, sizeof(cheats) - 1, file) == sizeof(cheats) - 1);
    assert(fclose(file) == 0);
    kj_cheats_load(folder, "heartgold", 1);

    /* Reproduction: menu open, ticks keep delivering. */
    assert(!s_menu_open);
    reset_counters();
    for (int i = 0; i < 5; ++i) {
        deliver_tick(false);
    }
    const unsigned closed_ticks = s_vblank_irqs;
    assert(closed_ticks == 5 && s_input_deliveries == 5);

    assert(NitroPort_MenuOpen());
    s_menu_open = true;
    assert(s_menu_open);
    for (int i = 0; i < 10; ++i) {
        deliver_tick(false);
    }
    const unsigned open_ticks = s_vblank_irqs - closed_ticks;
    printf("repro: menu open, %u ticks delivered, %u menu draws, %u key polls\n", open_ticks,
           s_menu_draws, s_menu_key_polls);
    assert(open_ticks == 10);
    assert(s_menu_draws == 10 && s_menu_key_polls == 10);
    assert(NitroPort_MenuClose());
    s_menu_open = false;
    assert(!s_menu_open);
    for (int i = 0; i < 5; ++i) {
        deliver_tick(false);
    }
    assert(s_vblank_irqs == closed_ticks + open_ticks + 5);

    /* Stopping-point proof: gating those same ticks freezes the menu too. */
    assert(NitroPort_MenuOpen());
    s_menu_open = true;
    reset_counters();
    for (int i = 0; i < 10; ++i) {
        deliver_tick(true);
    }
    printf("gated: menu open, %u ticks delivered, %u menu draws, %u key polls\n", s_vblank_irqs,
           s_menu_draws, s_menu_key_polls);
    assert(s_vblank_irqs == 0 && s_input_deliveries == 0);
    assert(s_menu_draws == 0 && s_menu_key_polls == 0);
    assert(NitroPort_MenuClose());
    s_menu_open = false;

    /* Model of the locked route for the coming port waves. */
    assert(NitroPort_MenuOpen());
    assert(NitroPort_MenuIsOpen());
    reset_counters();
    for (int i = 0; i < 10; ++i) {
        deliver_tick_port_waves();
    }
    printf("port-wave model: menu open, %u frames, %u field ticks, %u menu draws, %u key polls\n",
           s_vblank_irqs, s_field_ticks, s_menu_draws, s_menu_key_polls);
    assert(s_vblank_irqs == 10 && s_input_deliveries == 0 && s_field_ticks == 0);
    assert(s_menu_draws == 10 && s_menu_key_polls == 10);
    assert(NitroPort_MenuClose());
    assert(!NitroPort_MenuIsOpen());
    for (int i = 0; i < 5; ++i) {
        deliver_tick_port_waves();
    }
    assert(s_field_ticks == 5 && s_menu_draws == 10 && s_menu_key_polls == 10);

    remove(path);
    assert(rmdir(folder) == 0);
    printf("d4_menu_tick_repro: reproduction confirmed; engine-only tick gate breaks the menu\n");
    return 0;
}
