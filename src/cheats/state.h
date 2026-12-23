/*
 * state.h: the file that holds what cheat scripts remember.
 *
 * It sits beside the save and never inside it. Each time the game saves, a
 * record is added that carries the save's own counter and checksum. Loading a
 * save finds its record, so a reset without saving undoes what the scripts
 * learned since, exactly as it undoes the rest. The last few records are kept.
 *
 * Independent of libctru, so tests/native compiles it directly. Game thread
 * only, or the main thread before the game starts.
 */

#ifndef KJ_CHEATS_STATE_H
#define KJ_CHEATS_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KJ_STATE_RECORDS 8
#define KJ_STATE_BYTES 4096 /* in one record */

typedef struct {
    uint32_t trainer;  /* the player's full trainer ID */
    uint32_t counter;  /* how often this save was written */
    uint32_t checksum; /* of the save itself */
} kj_state_key;

typedef enum {
    KJ_STATE_NONE,    /* nothing was ever kept for this player */
    KJ_STATE_LATER,   /* only records from after this save */
    KJ_STATE_EARLIER, /* the newest record from before this save */
    KJ_STATE_EXACT,
} kj_state_match;

/* Reads the file at `path`, or starts empty. False without memory. */
bool kj_state_open(const char *path);

/* Finds the record for a save. `*data` is borrowed until the next store or
 * close, and NULL unless the
 * match is KJ_STATE_EARLIER or KJ_STATE_EXACT. */
kj_state_match kj_state_find(const kj_state_key *key, const uint8_t **data, size_t *length);

/* Adds a record, or replaces the one with this key, and writes the file. The
 * old file stays until the new one is complete. False when it wasn't written. */
bool kj_state_store(const kj_state_key *key, const uint8_t *data, size_t length);

/* Frees everything. Safe without a matching open. */
void kj_state_close(void);

#endif
