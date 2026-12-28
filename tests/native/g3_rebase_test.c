/* An open primitive's retained vertices must never rebase below a block base.
 *
 * Two guards cover the class:
 *  1. rec_open_prim_rebasable rejects a recording whose needed open-primitive
 *     vertices sit in an earlier block than the last recorded block.
 *  2. dl_replay_tail_restore falls back to list_v0 + rel for any entry with
 *     prim_rel below last_block_rel, so a bad entry cannot wrap to a wild
 *     vertex index.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include SOURCE

unsigned char NitroPort_IoReg[0x1000];
#ifndef HGSS_PROFILE_OFF
static uint64_t mock_tick;
uint64_t svcGetSystemTick(void) {
    return ++mock_tick;
}
#endif
void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

int main(void) {
    kj_g3_storage st;
    for (int i = 0; i < 2; ++i) {
        st.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        st.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
    }
    kj_g3_init(&st);

    /* Recording reproduction: an unlit strip held open across a state
     * command (which splits the display list into two blocks) so the last
     * two strip vertices span the block boundary. The final block holds
     * only vertex 4, so prim_rel[0] = 3 sits below its base of 4. */
    const uint32_t split[] = {
        0x29u, 0x001f00c0u,         /* ATTR: opaque alpha so strips emit triangles */
        0x40u, 2u,                  /* BEGIN GX_TRIANGLE_STRIP */
        0x23u, 0u, 0u,              /* vertex 0 (block 0) */
        0x23u, 0x10000u, 0u,        /* vertex 1 */
        0x23u, 0x20000u, 0u,        /* vertex 2 */
        0x23u, 0x30000u, 0u,        /* vertex 3 */
        0x2Bu, 0u,                  /* TEX_PLTT: state command ends block 0 */
        0x23u, 0x40000u, 0u,        /* vertex 4 (only vertex of block 1) */
    };
    const uint32_t continuation[] = {
        0x23u, 0x50000u, 0u,        /* vertex 5 continues the open strip */
        0x23u, 0x60000u, 0u,        /* vertex 6 */
        0x41u,                      /* END */
    };
    NitroPort_GxFifoWords(split, sizeof(split) / sizeof(split[0]));
    const dl_entry *rec = dl_slot(split, sizeof(split) / sizeof(split[0]));
    assert(rec != NULL);
    assert(rec->never); /* unrecordable: needed prim_rel below the last block */
    NitroPort_GxFifoWords(continuation, sizeof(continuation) / sizeof(continuation[0]));
    NitroPort_GxDirectWrite(0x50u, 0u);
    const kj_g3_frame *f = kj_g3_take_frame();
    assert(f != NULL && f->vert_count == 7u);

    /* Direct replay-tail reproduction with a vertex-reuse gap before the
     * last block: list_v0 = 70, last_block_rel = 8, last_block_v0 = 100.
     * Needed strip vertices are list-relative 3 and 9 (the first sits in
     * an earlier block). Without the guard, 3 - 8 wraps to 0xFFFFFFFB and
     * the rebased vertex is 95 instead of 73. */
    dl_entry e;
    memset(&e, 0, sizeof(e));
    e.exit.in_begin = true;
    e.exit.primitive = 2; /* strip: need = 2 */
    e.exit.prim_count = 3;
    e.exit.prim_rel[0] = 3;
    e.exit.prim_rel[1] = 9;
    const uint32_t list_v0 = 70u, last_block_v0 = 100u, last_block_rel = 8u;
    dl_replay_tail_restore(&e, list_v0, last_block_v0, last_block_rel);
    assert(s_prim_verts[0] == list_v0 + 3u);
    assert(s_prim_verts[1] == last_block_v0 + (9u - last_block_rel));

    printf("PASS g3 rebase: open-primitive underflow rejected and guarded\n");
    return 0;
}
