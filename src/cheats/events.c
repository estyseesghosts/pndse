/*
 * events.c: the table of events.
 */

#include "cheats/events.h"

#include "compat/nitro/include/nitro_port_cheats.h"

#include <string.h>

#define SPECIES_MAX 493
#define LEVEL_MAX 100
#define NATURE_MAX 24
#define EXP_MAX 1640000 /* the most any species needs for level 100 */

#define SEES(n) {.name = (n)}
#define SEES_BOOL(n) {.name = (n), .is_bool = true}
#define SETS(n, lo, hi) {.name = (n), .min = (lo), .max = (hi), .writable = true}
#define SETS_BOOL(n) {.name = (n), .max = 1, .is_bool = true, .writable = true}

static const kj_event s_events[NITRO_PORT_EVENT_COUNT] = {
    [NITRO_PORT_EVENT_REPEL_CHECK] = {"repel_check", {SETS_BOOL("active")}, false},
    [NITRO_PORT_EVENT_REPEL_END] = {"repel_end", {{0}}, false},
    [NITRO_PORT_EVENT_WILD_PICK] = {"wild_pick",
                                    {SETS("species", 1, SPECIES_MAX), SETS("level", 1, LEVEL_MAX),
                                     SEES("area"), SEES("method")},
                                    false},
    [NITRO_PORT_EVENT_WILD_MADE] = {"wild_made",
                                    {SEES("species"), SEES("level"), SETS_BOOL("shiny"),
                                     SETS("nature", 0, NATURE_MAX)},
                                    false},
    [NITRO_PORT_EVENT_WILD_BATTLE] = {"wild_battle",
                                      {SEES("area"), SEES("species"), SEES("level"),
                                       SEES_BOOL("shiny"), SEES_BOOL("catchable")},
                                      false},
    [NITRO_PORT_EVENT_TRAINER_PARTY] = {"trainer_party",
                                        {SEES("trainer"), SEES_BOOL("ally"), SEES("slot"),
                                         SEES("count"), SETS("species", 1, SPECIES_MAX),
                                         SETS("level", 1, LEVEL_MAX)},
                                        false},
    [NITRO_PORT_EVENT_EXP] = {"exp",
                              {SEES("slot"), SEES("level"), SEES_BOOL("fought"), SEES("full"),
                               SETS("amount", 0, EXP_MAX)},
                              false},
    [NITRO_PORT_EVENT_FAINTED] = {"fainted", {SEES("side"), SEES("slot"), SEES("species")}, false},
    [NITRO_PORT_EVENT_BATTLE_ITEM] = {"battle_item", {SEES("item"), SETS_BOOL("refuse")}, false},
    [NITRO_PORT_EVENT_BALL_TRY] = {"ball_try",
                                   {SEES("item"), SEES("species"), SEES_BOOL("shiny"),
                                    SETS_BOOL("refuse")},
                                   false},
    [NITRO_PORT_EVENT_CATCH_ROLL] = {"catch_roll",
                                     {SEES("item"), SEES("species"), SEES_BOOL("shiny"),
                                      SETS("shakes", 0, 4)},
                                     false},
    [NITRO_PORT_EVENT_NICKNAME] = {"nickname", {SEES("species"), SETS_BOOL("required")}, false},
    [NITRO_PORT_EVENT_BATTLE_END] = {"battle_end", {SEES("result"), SEES_BOOL("wild")}, true},
    [NITRO_PORT_EVENT_ITEM_SPEND] = {"item_spend",
                                     {SEES("item"), SEES("count"), SEES_BOOL("teaching"),
                                      SETS_BOOL("keep")},
                                     false},
    [NITRO_PORT_EVENT_LEVEL_UP] =
        {"level_up", {SEES("slot"), SEES("species"), SEES("level"), SETS_BOOL("allow")}, false},
    [NITRO_PORT_EVENT_GIFT] = {"gift",
                               {SETS("species", 1, SPECIES_MAX), SETS("level", 1, LEVEL_MAX),
                                SEES_BOOL("egg")},
                               false},
    [NITRO_PORT_EVENT_MAP_ENTER] = {"map_enter", {SEES("map"), SEES("area")}, true},
    [NITRO_PORT_EVENT_BLACKOUT] = {"blackout", {{0}}, true},
};

const kj_event *kj_event_get(int index) {
    return &s_events[index];
}

int kj_event_find(const char *name) {
    for (int i = 0; i < NITRO_PORT_EVENT_COUNT; ++i) {
        if (strcmp(s_events[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

size_t kj_event_field_count(const kj_event *event) {
    size_t count = 0;
    while (count < KJ_EVENT_MAX_FIELDS && event->fields[count].name != NULL) {
        ++count;
    }
    return count;
}

const kj_event_field *kj_event_find_field(const kj_event *event, const char *name) {
    const size_t count = kj_event_field_count(event);
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(event->fields[i].name, name) == 0) {
            return &event->fields[i];
        }
    }
    return NULL;
}
