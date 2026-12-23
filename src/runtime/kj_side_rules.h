#ifndef KJ_RUNTIME_KJ_SIDE_RULES_H
#define KJ_RUNTIME_KJ_SIDE_RULES_H

#include <stddef.h>
#include <stdint.h>

/*
 * How a text BG goes on into the wide screen's sides, for scenes with no
 * wide layout of their own.
 *
 * A rule names a layer by the hash of its map and tiles (not its colours, so
 * it holds through a fade) and says where the side columns come from. Every
 * pixel is the running game's own, taken from its video memory: no picture
 * is stored in the program or its source.
 */
typedef enum kj_side_kind {
    KJ_SIDE_MAP,    /* the map as it goes on beyond the DS columns */
    KJ_SIDE_EDGE,   /* the first and last DS columns repeated */
    KJ_SIDE_MIRROR, /* the map, mirrored about columns `left` and `right` */
    KJ_SIDE_BEND,   /* concentric arcs: the 32 columns nearest each edge,
                     * moved down so that the arcs go on curving */
} kj_side_kind;

typedef struct kj_side_rule {
    uint64_t art; /* the "tiles" hash in the "[wide art]" log line */
    /* A kj_side_kind. The game's code and the engine's are compiled with
     * different enum sizes, so no enum may be a member here. */
    uint8_t kind;
    /* MIRROR: the map columns [left, right) that hold the drawing. */
    int16_t left, right;
    /* BEND: how far an arc has fallen 128 columns from the screen's middle,
     * in lines, at the top and at the bottom of the screen. */
    int16_t fall_top, fall_bottom;
} kj_side_rule;

_Static_assert(offsetof(kj_side_rule, left) == 10 && offsetof(kj_side_rule, fall_bottom) == 16 &&
                   sizeof(kj_side_rule) == 24,
               "the game and the engine must agree on the layout of a rule");

/* The game's rules (none: *count is 0). They live as long as the program. */
const kj_side_rule *kj_side_rules(uint32_t *count);

#endif
