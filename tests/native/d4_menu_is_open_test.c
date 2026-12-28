/*
 * d4_menu_is_open_test.c: A3#12 truth-table test for NitroPort_MenuIsOpen().
 *
 * Links the real src/cheats/menu.c. The query is a pure view of the existing
 * s_menu: 0 before any menu, 1 after a successful NitroPort_MenuOpen(), 0
 * again after NitroPort_MenuClose(), and 0 when MenuOpen fails.
 */

#include "compat/nitro/include/nitro_port_menu.h"
#include "app/cheats.h"
#include "cheats_game.h"
#include "compat/nitro/include/nitro_port.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The pretend game's answers, as in cheats_menu_test.c and d4_menu_tick_repro.c. */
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

void NitroPort_SetButtons(u16 held, BOOL lidClosed) {
    (void)held;
    (void)lidClosed;
}

void NitroPort_SetTouch(BOOL down, u16 x, u16 y) {
    (void)down;
    (void)x;
    (void)y;
}

static void write_cheats(const char *folder, const char *text) {
    char path[512];
    FILE *file;

    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(text, 1, strlen(text), file) == strlen(text));
    assert(fclose(file) == 0);
}

static void remove_cheats(const char *folder) {
    char path[512];

    snprintf(path, sizeof(path), "%s/cheats.txt", folder);
    assert(remove(path) == 0);
    assert(rmdir(folder) == 0);
}

int main(void) {
    char on_folder[] = "d4-menu-is-open-on-XXXXXX";
    char off_folder[] = "d4-menu-is-open-off-XXXXXX";

    assert(mkdtemp(on_folder) != NULL);
    assert(mkdtemp(off_folder) != NULL);
    write_cheats(on_folder, "menu = on\n");
    write_cheats(off_folder, "menu = off\n");
    kj_cheats_load(on_folder, "heartgold", 1);

    /* Before any menu. */
    assert(!NitroPort_MenuIsOpen());

    /* Successful open, through menu activity, then close. */
    assert(NitroPort_MenuOpen());
    assert(NitroPort_MenuIsOpen());
    assert(NitroPort_MenuPress(NITRO_PORT_MENU_KEY_DOWN) != 0);
    assert(NitroPort_MenuIsOpen());
    assert(NitroPort_MenuClose());
    assert(!NitroPort_MenuIsOpen());

    /* A second cycle, to show the view follows s_menu and not a one-shot flag. */
    assert(NitroPort_MenuOpen());
    assert(NitroPort_MenuIsOpen());
    assert(NitroPort_MenuClose());
    assert(!NitroPort_MenuIsOpen());

    /* A failed open must not make the view true. */
    kj_cheats_load(off_folder, "heartgold", 1);
    assert(!NitroPort_MenuOpen());
    assert(!NitroPort_MenuIsOpen());

    remove_cheats(on_folder);
    remove_cheats(off_folder);
    printf("d4_menu_is_open: 0 -> open -> 1 -> close -> 0, failed open -> 0\n");
    return 0;
}
