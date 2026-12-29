/*
 * scripts.h: runs cheat scripts in a closed-off Lua.
 *
 * A script gets a few harmless functions, `on` to listen to events, `set` for
 * the built-in switches and `option` for its settings. It cannot open files,
 * load code or see an address. One that fails, loops or eats memory is turned
 * off with a line in the log, and the game keeps its own answer.
 *
 * Independent of libctru, so tests/native compiles it directly. Game thread
 * only, or the main thread before the game starts.
 */

#ifndef KJ_CHEATS_SCRIPTS_H
#define KJ_CHEATS_SCRIPTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KJ_SCRIPTS_MAX 96
#define KJ_SCRIPT_NAME_MAX 31

typedef struct {
    const char *game; /* "heartgold", "soulsilver" or "platinum"; borrowed */
    uint32_t seed;    /* for roll() */
} kj_scripts_config;

/* Allocates the scripts' memory. False when there is none, and then no script
 * can run. */
bool kj_scripts_open(const kj_scripts_config *config);

/* Runs one script's file, after which its handlers are live. `settings` is the
 * text of cheats.txt, where lines like `name.limit = 30` become option.limit.
 * Nothing is borrowed. False when the script failed, and it is then off. */
bool kj_scripts_run(const char *name, const char *source, size_t length, const char *settings,
                    size_t settings_length);

/* Whether a script has set the built-in switch `index`, on or off, or read it
 * while its file ran. Changing it then takes a fresh start of the scripts. */
bool kj_scripts_touched_switch(int index);

/* Whether a script's file is running now, before the game has started. */
bool kj_scripts_loading(void);

/* Whether the event being handled lets scripts change the bag, the money and the
 * party. */
bool kj_scripts_in_field(void);

/* Pages that scripts add to the menu with page("Title", function() ... end). */
#define KJ_PAGE_TEXT 32

typedef struct {
    char left[KJ_PAGE_TEXT], right[KJ_PAGE_TEXT];
} kj_page_row;

int kj_scripts_page_count(void);
/* Borrowed until the scripts are closed. `page` is below the count. */
const char *kj_scripts_page_title(int page);
/* Asks the script for its rows and returns how many there are, up to `max`. A
 * script that fails is turned off, and then the counts change. */
int kj_scripts_page_rows(int page, kj_page_row *rows, int max);

/* Gives each script the `save` it had in `data`, from kj_scripts_keep. What a
 * script's file put there is the start for anything missing. With no data every
 * script starts over. Copies what it needs. */
void kj_scripts_restore(const uint8_t *data, size_t length);

/* Collects what every script keeps, including the ones that are off today, and
 * returns its size. */
size_t kj_scripts_keep(uint8_t *out, size_t size);

/* Frees everything. Safe without a matching open. */
void kj_scripts_close(void);

#endif
