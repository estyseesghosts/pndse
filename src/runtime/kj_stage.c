/*
 * kj_stage.c: let characters walk out of the wider field picture before removal.
 *
 * A script removes an actor once it leaves the DS area. On 1x and wide legacy
 * views the player can still see outside that area, so the actor is parked
 * here instead of being deleted. It is hidden from scripts, collisions and
 * saves until it walks past the visible edge or runs out of time.
 */
#include "../compat/nitro/include/nitro_port_stage.h"

#include "kj_bridge.h"
#include "kj_field_view.h"

/* Declared locally so this module stays host-testable without NitroSDK headers. */
extern void NitroPort_Log(const char *fmt, ...);

#define STAGE_DS_W 256
#define STAGE_DS_H 192
#define STAGE_MAX_STEPS 12
#define STAGE_MAX_CALLS 600
#define STAGE_MAX_LOGS 32

typedef struct {
    const void *actor; /* borrowed identity; never dereferenced */
    unsigned int steps;
    unsigned int calls;
    uint32_t view_generation;
    uint32_t effective_mode;
    uint32_t scene_id;
    bool upper_field;
    int direction;
} stage_entry;

static stage_entry s_entries[NITRO_PORT_STAGE_MAX];
static unsigned int s_log_count;

static int stage_find(const void *actor) {
    if (actor == NULL) {
        return -1;
    }

    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        if (s_entries[i].actor == actor) {
            return i;
        }
    }
    return -1;
}

static void stage_release(int slot) {
    s_entries[slot].actor = NULL;
}

static bool stage_overlaps(const NitroPortStageBox *box, int x0, int y0, int x1, int y1) {
    return box->x0 < x1 && box->x1 > x0 && box->y0 < y1 && box->y1 > y0;
}

static bool stage_overlaps_visible(const NitroPortStageBox *box,
                                   const kj_field_view_desc *view) {
    /* Only compare with vis_*; no float arithmetic in the per-frame path. */
    return (float)box->x0 < view->vis_x1 && (float)box->x1 > view->vis_x0 &&
           (float)box->y0 < view->vis_y1 && (float)box->y1 > view->vis_y0;
}

static bool stage_overlaps_ds(const NitroPortStageBox *box) {
    return stage_overlaps(box, 0, 0, STAGE_DS_W, STAGE_DS_H);
}

static bool stage_view_wide(const kj_field_view_desc *view) {
    const bool wider = view->vis_x0 < 0.0f || view->vis_x1 > (float)STAGE_DS_W ||
                       view->vis_y0 < 0.0f || view->vis_y1 > (float)STAGE_DS_H;
    if (!wider) {
        return false;
    }
    /* Legacy is wider by a few tens of pixels, so it gets the same rule as 1x. */
    return view->effective_mode == KJ_FIELD_VIEW_1X ||
           view->effective_mode == KJ_FIELD_VIEW_LEGACY;
}

static bool stage_in_field(const kj_field_view_desc *view) {
    return view->upper_field && view->scene_id == KJ_SCREEN_FIELD;
}

static bool stage_same_view(const stage_entry *entry, const kj_field_view_desc *view) {
    return entry->view_generation == view->view_generation &&
           entry->effective_mode == view->effective_mode &&
           entry->scene_id == view->scene_id && entry->upper_field == view->upper_field;
}

static bool stage_blocked(unsigned int blocked, int direction) {
    if (direction < 0 || direction >= 4) {
        return false;
    }
    return (blocked & (1u << direction)) != 0u;
}

/* A direction leads out only when the whole box is already past that DS edge. */
static bool stage_leads_out(const NitroPortStageBox *box, int direction) {
    switch (direction) {
    case NITRO_PORT_STAGE_UP:
        return box->y1 <= 0;
    case NITRO_PORT_STAGE_DOWN:
        return box->y0 >= STAGE_DS_H;
    case NITRO_PORT_STAGE_LEFT:
        return box->x1 <= 0;
    case NITRO_PORT_STAGE_RIGHT:
        return box->x0 >= STAGE_DS_W;
    default:
        return false;
    }
}

/* vis_* are whole DS pixels; snap once so the step choice stays integer. */
static int stage_distance_to_edge(const NitroPortStageBox *box,
                                  const kj_field_view_desc *view, int direction) {
    switch (direction) {
    case NITRO_PORT_STAGE_UP:
        return box->y0 - (int)view->vis_y0;
    case NITRO_PORT_STAGE_DOWN:
        return (int)view->vis_y1 - box->y1;
    case NITRO_PORT_STAGE_LEFT:
        return box->x0 - (int)view->vis_x0;
    default:
        return (int)view->vis_x1 - box->x1;
    }
}

static int stage_choose_direction(const NitroPortStageBox *box,
                                  const kj_field_view_desc *view, int current,
                                  unsigned int blocked) {
    if (stage_leads_out(box, current) && !stage_blocked(blocked, current)) {
        return current;
    }

    static const int order[4] = {
        NITRO_PORT_STAGE_UP, NITRO_PORT_STAGE_DOWN, NITRO_PORT_STAGE_LEFT,
        NITRO_PORT_STAGE_RIGHT,
    };
    int best = -1;
    int best_distance = 0;
    for (int i = 0; i < 4; ++i) {
        const int direction = order[i];
        if (!stage_leads_out(box, direction) || stage_blocked(blocked, direction)) {
            continue;
        }
        const int distance = stage_distance_to_edge(box, view, direction);
        if (best < 0 || distance < best_distance) {
            best = direction;
            best_distance = distance;
        }
    }
    return best;
}

static void stage_log(const char *what, const NitroPortStageBox *box) {
    if (s_log_count >= STAGE_MAX_LOGS) {
        return;
    }
    ++s_log_count;
    NitroPort_Log("[stage] %s at %d..%d %d..%d", what, box->x0, box->x1, box->y0,
                  box->y1);
}

int NitroPort_StageLeave(const void *actor, const NitroPortStageBox *box, int direction) {
    if (actor == NULL || box == NULL) {
        return 0;
    }
    if (stage_find(actor) >= 0) {
        return 1; /* already leaving; never make a second entry */
    }

    int slot = -1;
    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        if (s_entries[i].actor == NULL) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return 0;
    }

    const kj_field_view_desc *view = kj_field_view_current();
    if (!stage_in_field(view) || !stage_view_wide(view) ||
        !stage_overlaps_visible(box, view) || stage_overlaps_ds(box)) {
        return 0;
    }

    stage_entry *entry = &s_entries[slot];
    entry->actor = actor;
    entry->steps = 0;
    entry->calls = 0;
    entry->view_generation = view->view_generation;
    entry->effective_mode = view->effective_mode;
    entry->scene_id = view->scene_id;
    entry->upper_field = view->upper_field;
    entry->direction = direction;
    stage_log("keeps", box);
    return 1;
}

int NitroPort_StageNext(const void *actor, const NitroPortStageBox *box, int ready,
                        unsigned int blocked, int *direction) {
    const int slot = stage_find(actor);
    if (slot < 0) {
        return NITRO_PORT_STAGE_REMOVE;
    }
    if (direction == NULL) {
        stage_release(slot);
        return NITRO_PORT_STAGE_REMOVE;
    }

    stage_entry *entry = &s_entries[slot];
    const kj_field_view_desc *view = kj_field_view_current();
    ++entry->calls;
    /* Bounded steps and calls make it impossible for one actor to stay for ever. */
    if (entry->steps >= STAGE_MAX_STEPS || entry->calls >= STAGE_MAX_CALLS ||
        !stage_same_view(entry, view) || !stage_in_field(view) ||
        !stage_view_wide(view) || box == NULL ||
        !stage_overlaps_visible(box, view)) {
        stage_release(slot);
        return NITRO_PORT_STAGE_REMOVE;
    }

    if (!ready) {
        return NITRO_PORT_STAGE_WAIT;
    }

    const int chosen = stage_choose_direction(box, view, entry->direction, blocked);
    if (chosen < 0) {
        stage_release(slot);
        return NITRO_PORT_STAGE_REMOVE;
    }
    entry->direction = chosen;
    ++entry->steps;
    *direction = chosen;
    return NITRO_PORT_STAGE_WALK;
}

int NitroPort_StageIsLeaving(const void *actor) {
    return stage_find(actor) >= 0 ? 1 : 0;
}

void NitroPort_StageForget(const void *actor) {
    const int slot = stage_find(actor);
    if (slot >= 0) {
        stage_release(slot);
    }
}

void NitroPort_StageClear(void) {
    for (int i = 0; i < NITRO_PORT_STAGE_MAX; ++i) {
        s_entries[i].actor = NULL;
    }
}

int NitroPort_StageEnter(const NitroPortStageBox *box) {
    if (box == NULL) {
        return 0;
    }

    const kj_field_view_desc *view = kj_field_view_current();
    const bool appears = stage_in_field(view) && stage_view_wide(view) &&
                         stage_overlaps_visible(box, view) && !stage_overlaps_ds(box);
    if (appears) {
        stage_log("appears", box);
    }
    return appears ? 1 : 0;
}
