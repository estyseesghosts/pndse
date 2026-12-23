/*
 * kj_g3_vertex_reuse.h: leave a model's vertices where they already are.
 *
 * Geometry goes into two frame buffers in turn, each filled front to back. A
 * block of retained vertices that would land where the same block, with the
 * same palette slot, was written when this buffer was last filled is still
 * there, so replay need not copy it. When something before it is gone this
 * time (culled, usually), the write position moves forward to it and leaves a
 * gap no index refers to.
 *
 * Everything at or after the write position is still the buffer's previous
 * contents, which is all the reasoning this needs: records behind the
 * position are dead. Include only from engine/src/runtime.
 */
#ifndef KJ_G3_VERTEX_REUSE_H
#define KJ_G3_VERTEX_REUSE_H

#include <stdbool.h>
#include <stdint.h>

/* What was written: `recording` is unique to one recording of a list. */
typedef struct kj_g3_reuse_tag {
    uint32_t recording;
    uint32_t block;
    uint32_t slot;
} kj_g3_reuse_tag;

/* Where the block goes, at or after `at`. *present is set when its vertices
 * are there already; otherwise the result is `at` and the caller writes them.
 * `needed` is the most vertices the rest of the list can take: the buffer's
 * capacity check for the whole list stays valid after a move. */
uint32_t kj_g3_vertex_reuse_place(const kj_g3_reuse_tag *tag, uint32_t at, uint32_t needed,
                                  bool *present);
/* The buffer being filled is complete, with its write position at the end;
 * the other one is filled next. Not called for a discarded scene, which
 * writes no vertices. */
void kj_g3_vertex_reuse_swap(uint32_t vert_count);
/* Vertices skipped so far in the buffer being filled. */
uint32_t kj_g3_vertex_reuse_gaps(void);

#endif
