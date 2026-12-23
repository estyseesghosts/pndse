/*
 * kj_g3_vertex_reuse.c: see kj_g3_vertex_reuse.h.
 */
#include "kj_g3_vertex_reuse.h"

#include "kj_bridge.h"

#define REUSE_RECORDS 1024u
/* Records examined for a block that is not at the write position. */
#define REUSE_LOOKAHEAD 16u
#define REUSE_MAX_GAPS 4096u

typedef struct reuse_record {
    kj_g3_reuse_tag tag;
    uint32_t vertex;
} reuse_record;

typedef struct reuse_buffer {
    /* One list describes the previous filling, the other the current one. */
    reuse_record records[2][REUSE_RECORDS];
    uint32_t count[2];
    unsigned current;
} reuse_buffer;

static reuse_buffer s_buffers[2];
static unsigned s_filling;
static uint32_t s_cursor; /* first record of the previous filling not behind the position */
static uint32_t s_gaps;
static uint32_t s_gap_budget;

static bool tag_equal(const kj_g3_reuse_tag *a, const kj_g3_reuse_tag *b) {
    return a->recording == b->recording && a->block == b->block && a->slot == b->slot;
}

/* The block's place in the previous filling, or `at` when it has none. */
static uint32_t find(const kj_g3_reuse_tag *tag, uint32_t at, uint32_t needed, bool *present) {
    const reuse_buffer *b = &s_buffers[s_filling];
    const reuse_record *previous = b->records[b->current ^ 1u];
    const uint32_t count = b->count[b->current ^ 1u];

    while (s_cursor < count && previous[s_cursor].vertex < at) {
        ++s_cursor;
    }
    for (uint32_t i = s_cursor; i < count && i < s_cursor + REUSE_LOOKAHEAD; ++i) {
        const uint32_t vertex = previous[i].vertex;

        if (vertex - at > s_gap_budget - s_gaps || vertex + needed > KJ_G3_MAX_VERTS) {
            break;
        }
        if (tag_equal(&previous[i].tag, tag)) {
            s_cursor = i + 1u;
            s_gaps += vertex - at;
            *present = true;
            return vertex;
        }
    }
    return at;
}

uint32_t kj_g3_vertex_reuse_place(const kj_g3_reuse_tag *tag, uint32_t at, uint32_t needed,
                                  bool *present) {
    reuse_buffer *b = &s_buffers[s_filling];

    *present = false;
    const uint32_t vertex = find(tag, at, needed, present);
    uint32_t *const count = &b->count[b->current];
    if (*count < REUSE_RECORDS) {
        reuse_record *record = &b->records[b->current][(*count)++];

        record->tag = *tag;
        record->vertex = vertex;
    }
    return vertex;
}

void kj_g3_vertex_reuse_swap(uint32_t vert_count) {
    /* Gaps may use half of what the last scene left free, so that they do not
     * make a scene overflow that fitted without them. */
    const uint32_t spare = vert_count < KJ_G3_MAX_VERTS ? (KJ_G3_MAX_VERTS - vert_count) / 2u : 0u;

    s_gap_budget = spare < REUSE_MAX_GAPS ? spare : REUSE_MAX_GAPS;
    s_gaps = 0;
    s_cursor = 0;
    s_filling ^= 1u;
    reuse_buffer *b = &s_buffers[s_filling];
    b->current ^= 1u;
    b->count[b->current] = 0;
}

uint32_t kj_g3_vertex_reuse_gaps(void) {
    return s_gaps;
}
