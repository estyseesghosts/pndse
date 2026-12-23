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

#define KJ_SCRIPTS_MAX 64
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

/* Whether a script's file is running now, before the game has started. */
bool kj_scripts_loading(void);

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
