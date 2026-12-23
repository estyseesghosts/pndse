/*
 * events.h: what scripts can listen to, and what they may change.
 *
 * To add an event, add it to NitroPortCheatEvent, describe it in events.c and
 * call NitroPort_CheatEvent from the game. The runtime needs no change.
 */

#ifndef KJ_CHEATS_EVENTS_H
#define KJ_CHEATS_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KJ_EVENT_MAX_FIELDS 13

typedef struct {
    const char *name;
    int32_t min, max; /* the values a script may set */
    bool is_bool;     /* true and false in Lua, 1 and 0 in the game */
    bool writable;
} kj_event_field;

typedef struct {
    const char *name;
    kj_event_field fields[KJ_EVENT_MAX_FIELDS]; /* in the game's order */
    bool quiet; /* a pause is already on screen, so memory is tidied after it */
    bool field; /* the player stands in the field with no menu open, so scripts
                 * may hand out items and the like */
} kj_event;

/* The event numbered as in NitroPortCheatEvent. `index` must be in range. */
const kj_event *kj_event_get(int index);

/* The number of the event called `name`, or -1. */
int kj_event_find(const char *name);

size_t kj_event_field_count(const kj_event *event);

/* The field called `name`, or NULL. */
const kj_event_field *kj_event_find_field(const kj_event *event, const char *name);

#endif
