/* Clip-product memo: restoring a position stack slot many times with unchanged
 * content must yield the same clip bits as multiplying position by projection
 * every time, while interleaved stores, projection changes, stack pushes and
 * pops, mode changes, snapshots and picture swaps must invalidate the memo
 * wherever the product can change. Every observation is checked against an
 * independent model and against the game-visible result registers. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include SOURCE

#define CLIP_PICTURES 40u

unsigned char NitroPort_IoReg[0x1000];
#ifndef HGSS_PROFILE_OFF
static uint64_t mock_tick;
uint64_t svcGetSystemTick(void) {
    return ++mock_tick;
}
#endif

void NitroPort_Log(const char *fmt, ...) {
    assert(strstr(fmt, "MISMATCH") == NULL);
}

static uint64_t s_hash = 1469598103934665603ull;
static unsigned s_checks;

static void digest(const void *ptr, size_t count) {
    const unsigned char *bytes = ptr;
    while (count-- != 0) {
        s_hash = (s_hash ^ *bytes++) * 1099511628211ull;
    }
}

typedef struct clip_model {
    kj_g3_mtx proj, pos;
    kj_g3_mtx pos_stack[32], vec_stack[32];
    kj_g3_mtx proj_stack;
    unsigned sp;
} clip_model;

static clip_model s_m;

static void make_matrix(unsigned seed, kj_g3_mtx *m) {
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            const int32_t base = i == j ? 4096 : 0;
            m->m[i][j] = base + (int32_t)((seed * 97u + i * 31u + j * 17u) % 257u) - 128;
        }
    }
}

static void send_mode(uint32_t mode) {
    const uint32_t p = mode;
    execute(0x10, &p);
}

static void send_op0(unsigned op) {
    const uint32_t zero = 0;
    execute(op, &zero);
}

static void send_op1(unsigned op, uint32_t value) {
    const uint32_t p = value;
    execute(op, &p);
}

static void load_mode(uint32_t mode, const kj_g3_mtx *m) {
    uint32_t words[16];
    for (unsigned i = 0; i < 16; ++i) {
        words[i] = (uint32_t)m->m[i / 4][i % 4];
    }
    send_mode(mode);
    execute(0x16, words);
    if (mode == 0) {
        s_m.proj = *m;
    } else if (mode != 3) {
        s_m.pos = *m;
    }
}

static void build_4x3(kj_g3_mtx *m, const uint32_t *p) {
    kj_g3_mtx_identity(m);
    for (unsigned i = 0; i < 12; ++i) {
        m->m[i / 3][i % 3] = (int32_t)p[i];
    }
}

static void projection_mult(const uint32_t *p) {
    kj_g3_mtx m, want;
    build_4x3(&m, p);
    send_mode(0);
    execute(0x19, p);
    kj_g3_mtx_mul(&want, &m, &s_m.proj);
    s_m.proj = want;
    send_mode(2);
}

static void projection_scale(const uint32_t *p) {
    kj_g3_mtx m, want;
    kj_g3_mtx_identity(&m);
    for (unsigned i = 0; i < 3; ++i) {
        m.m[i][i] = (int32_t)p[i];
    }
    send_mode(0);
    execute(0x1B, p);
    kj_g3_mtx_mul(&want, &m, &s_m.proj);
    s_m.proj = want;
    send_mode(2);
}

static void projection_translate(const uint32_t *p) {
    kj_g3_mtx m, want;
    kj_g3_mtx_identity(&m);
    for (unsigned j = 0; j < 3; ++j) {
        m.m[3][j] = (int32_t)p[j];
    }
    send_mode(0);
    execute(0x1C, p);
    kj_g3_mtx_mul(&want, &m, &s_m.proj);
    s_m.proj = want;
    send_mode(2);
}

static void store_pos(unsigned slot) {
    send_mode(2);
    send_op1(0x13, slot);
    s_m.pos_stack[slot & 31u] = s_m.pos;
    s_m.vec_stack[slot & 31u] = s_m.pos;
}

static void restore_pos(unsigned slot) {
    send_mode(2);
    send_op1(0x14, slot);
    s_m.pos = s_m.pos_stack[slot & 31u];
}

static void push_pos(void) {
    send_mode(2);
    send_op0(0x11);
    s_m.pos_stack[s_m.sp & 31u] = s_m.pos;
    s_m.vec_stack[s_m.sp & 31u] = s_m.pos;
    s_m.sp = (s_m.sp + 1u) & 63u;
}

static void pop_pos(unsigned count) {
    send_mode(2);
    send_op1(0x12, count);
    s_m.sp = (s_m.sp - count) & 63u;
    s_m.pos = s_m.pos_stack[s_m.sp & 31u];
}

static void proj_push(void) {
    send_mode(0);
    send_op0(0x11);
    s_m.proj_stack = s_m.proj;
}

static void proj_store(void) {
    send_mode(0);
    send_op1(0x13, 0);
    s_m.proj_stack = s_m.proj;
}

static void proj_pop(void) {
    send_mode(0);
    send_op1(0x12, 1);
    s_m.proj = s_m.proj_stack;
    send_mode(2);
}

static void proj_restore(void) {
    send_mode(0);
    send_op1(0x14, 0);
    s_m.proj = s_m.proj_stack;
    send_mode(2);
}

static void expect_clip(const char *where) {
    kj_g3_mtx want;
    const kj_g3_mtx *got = clip_matrix();
    kj_g3_mtx_mul(&want, &s_m.pos, &s_m.proj);
    if (memcmp(got, &want, sizeof(want)) != 0) {
        fprintf(stderr, "clip mismatch at %s\n", where);
        abort();
    }
    digest(got, sizeof(*got));
    ++s_checks;
}

static void expect_sync(const char *where) {
    const kj_g3_mtx *got = clip_matrix();
    NitroPort_Gx3dSyncResults();
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t v;
        memcpy(&v, NitroPort_IoReg + 0x640 + 4 * i, 4);
        if (v != (uint32_t)got->m[i / 4][i % 4]) {
            fprintf(stderr, "sync clip register mismatch at %s\n", where);
            abort();
        }
    }
    digest(NitroPort_IoReg + 0x640, 64);
    ++s_checks;
}

static void expect_pos_test(int16_t x, int16_t y, int16_t z, const char *where) {
    const uint32_t p[2] = {(uint16_t)x | ((uint32_t)(uint16_t)y << 16), (uint16_t)z};
    kj_g3_mtx want;
    execute(0x71, p);
    kj_g3_mtx_mul(&want, &s_m.pos, &s_m.proj);
    for (unsigned j = 0; j < 4; ++j) {
        const int64_t o = ((int64_t)x * want.m[0][j] + (int64_t)y * want.m[1][j] +
                           (int64_t)z * want.m[2][j] + (int64_t)4096 * want.m[3][j]) >>
                          12;
        uint32_t v;
        memcpy(&v, NitroPort_IoReg + 0x620 + 4 * j, 4);
        if (v != (uint32_t)o) {
            fprintf(stderr, "pos test mismatch at %s\n", where);
            abort();
        }
    }
    digest(NitroPort_IoReg + 0x620, 16);
    ++s_checks;
}

static void poke_box_test(void) {
    const uint32_t p[3] = {0x10001000u, 0x00100010u, 0x00100010u};
    execute(0x70, p);
    digest(NitroPort_IoReg + 0x600, 4);
    ++s_checks;
}

static void apply_state_proj(const kj_g3_mtx *m) {
    dl_state st;
    memset(&st, 0, sizeof(st));
    st.mask = PS_PROJ;
    st.proj = *m;
    dl_state_apply(&st);
    s_m.proj = *m;
}

static void apply_state_pos(const kj_g3_mtx *m) {
    dl_state st;
    memset(&st, 0, sizeof(st));
    st.mask = PS_POS;
    st.pos = *m;
    dl_state_apply(&st);
    s_m.pos = *m;
}

static void apply_state_mode_proj(uint32_t mode, const kj_g3_mtx *m) {
    dl_state st;
    memset(&st, 0, sizeof(st));
    st.mask = PS_MODE | PS_PROJ;
    st.mode = (int)mode;
    st.proj = *m;
    dl_state_apply(&st);
    s_m.proj = *m;
}

static void store_bones(unsigned picture) {
    for (unsigned slot = 0; slot < 32; ++slot) {
        kj_g3_mtx m;
        make_matrix(slot * 131u + picture * 17u + 1u, &m);
        load_mode(2, &m);
        store_pos(slot);
    }
}

static void repeated_restores(unsigned picture) {
    kj_g3_mtx m;
    for (unsigned rep = 0; rep < 8; ++rep) {
        restore_pos(5);
        expect_clip("repeat slot 5");
        if ((rep & 1u) != 0 && (picture + rep) % 3u == 0) {
            expect_sync("repeat sync");
        }
        expect_pos_test((int16_t)(rep * 8 - 20), 12, (int16_t)(rep * 4 - 10), "repeat pos");
        poke_box_test();
    }
    for (unsigned round = 0; round < 4; ++round) {
        for (unsigned k = 0; k < 12; ++k) {
            const unsigned slot = (k * 7u + round * 3u) % 27u;
            restore_pos(slot);
            expect_clip("alternating slots");
        }
    }
    restore_pos(5);
    expect_clip("repeat after alternation");
    make_matrix(picture + 300u, &m);
    load_mode(2, &m);
    store_pos(5);
    restore_pos(5);
    expect_clip("interleaved store same slot 5");
    make_matrix(picture + 400u, &m);
    load_mode(2, &m);
    restore_pos(5);
    expect_clip("load then restore slot 5");
}

static void stores_and_dirty_clip(unsigned picture) {
    kj_g3_mtx a, b, c;
    make_matrix(picture + 500u, &a);
    load_mode(2, &a);
    store_pos(7);
    restore_pos(7);
    expect_clip("store then restore 7");
    make_matrix(picture + 600u, &b);
    load_mode(2, &b);
    store_pos(7);
    expect_clip("store while dirty keeps input");
    restore_pos(7);
    expect_clip("restore updated slot 7");
    make_matrix(picture + 700u, &c);
    load_mode(2, &c);
    restore_pos(7);
    expect_clip("restore old slot 7 after load");
    /* Store while the clip matrix is current: the stored matrix is the
     * current position, so the memo may keep the current clip for it. */
    restore_pos(7);
    expect_clip("current clip before store to 9");
    store_pos(9);
    restore_pos(9);
    expect_clip("restore slot 9 stored from current clip");
    /* Store while the clip is dirty: the old slot entry must not survive. */
    restore_pos(9);
    expect_clip("fill slot 9 cache");
    make_matrix(picture + 800u, &a);
    load_mode(2, &a);
    store_pos(9);
    restore_pos(9);
    expect_clip("restore slot 9 stored while dirty");
    /* Same content stored again after a restore. */
    restore_pos(9);
    expect_clip("fill slot 9 again");
    store_pos(9);
    restore_pos(9);
    expect_clip("restore slot 9 rewritten with same content");
}

static void projection_changes(unsigned picture) {
    kj_g3_mtx p;
    uint32_t p12[12], p3[3];

    restore_pos(3);
    expect_clip("before projection load");
    make_matrix(picture + 900u, &p);
    load_mode(0, &p);
    restore_pos(3);
    expect_clip("after projection load");

    restore_pos(3);
    expect_clip("fill before projection mult");
    for (unsigned i = 0; i < 12; ++i) {
        p12[i] = (uint32_t)((int32_t)((picture * 31u + i * 19u) % 129u) - 64);
    }
    p12[0] = p12[5] = p12[10] = 4096u;
    p12[9] = p12[10] = p12[11] = 0;
    projection_mult(p12);
    restore_pos(3);
    expect_clip("after projection mult");

    restore_pos(3);
    expect_clip("fill before projection scale");
    p3[0] = 5120u + picture;
    p3[1] = 3072u;
    p3[2] = 4096u + picture * 3u;
    projection_scale(p3);
    restore_pos(3);
    expect_clip("after projection scale");

    restore_pos(3);
    expect_clip("fill before projection translate");
    p3[0] = 1024u + picture * 7u;
    p3[1] = 2048u;
    p3[2] = 512u;
    projection_translate(p3);
    restore_pos(3);
    expect_clip("after projection translate");

    restore_pos(3);
    expect_clip("fill before projection push");
    proj_push();
    make_matrix(picture + 1000u, &p);
    load_mode(0, &p);
    restore_pos(3);
    expect_clip("under new projection before pop");
    proj_pop();
    restore_pos(3);
    expect_clip("after projection pop");

    restore_pos(3);
    expect_clip("fill before projection store");
    proj_store();
    make_matrix(picture + 1100u, &p);
    load_mode(0, &p);
    restore_pos(3);
    expect_clip("under new projection before restore");
    proj_restore();
    restore_pos(3);
    expect_clip("after projection restore");

    restore_pos(3);
    expect_clip("fill before state projection");
    make_matrix(picture + 1200u, &p);
    apply_state_proj(&p);
    restore_pos(3);
    expect_clip("after state projection apply");
    expect_sync("sync after state projection");

    make_matrix(picture + 1300u, &p);
    apply_state_pos(&p);
    expect_clip("after state position apply");
    restore_pos(3);
    expect_clip("slot 3 after state position apply");

    make_matrix(picture + 1400u, &p);
    apply_state_mode_proj(2, &p);
    restore_pos(3);
    expect_clip("after state mode and projection apply");
}

static void stack_and_mode_paths(unsigned picture) {
    kj_g3_mtx a, b, p;
    make_matrix(picture + 1500u, &a);
    load_mode(2, &a);
    push_pos();
    make_matrix(picture + 1600u, &b);
    load_mode(2, &b);
    restore_pos(5);
    expect_clip("before pop");
    pop_pos(1);
    expect_clip("after pop");
    restore_pos(5);
    expect_clip("slot 5 after pop");

    /* Mode 1 writes position as well as mode 2. */
    make_matrix(picture + 1700u, &a);
    load_mode(1, &a);
    store_pos(12);
    restore_pos(12);
    expect_clip("mode 1 store and restore");
    make_matrix(picture + 1800u, &b);
    load_mode(1, &b);
    store_pos(12);
    restore_pos(12);
    expect_clip("mode 1 second store");

    /* Texture-mode commands and stack do not touch clip. */
    restore_pos(12);
    expect_clip("before texture commands");
    make_matrix(picture + 1900u, &p);
    load_mode(3, &p);
    send_op0(0x11);
    send_op1(0x13, 1);
    send_op1(0x12, 1);
    send_op1(0x14, 1);
    restore_pos(12);
    expect_clip("after texture commands");

    /* Mode switches alone keep the clip inputs. */
    restore_pos(12);
    expect_clip("before mode switch");
    send_mode(0);
    send_mode(3);
    send_mode(1);
    send_mode(2);
    restore_pos(12);
    expect_clip("after mode switch");
}

static void check_picture(unsigned picture) {
    store_bones(picture);
    repeated_restores(picture);
    stores_and_dirty_clip(picture);
    projection_changes(picture);
    stack_and_mode_paths(picture);
    restore_pos(5);
    expect_clip("picture end slot 5");
    expect_sync("picture end sync");
    send_op1(0x50, 0);
    restore_pos(5);
    expect_clip("after swap slot 5");
    restore_pos(5);
    expect_clip("second restore after swap slot 5");
    expect_sync("post-swap sync");
}

int main(void) {
    kj_g3_storage storage;
    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
        assert(storage.verts[i] != NULL && storage.indices[i] != NULL);
    }
    kj_g3_init(&storage);
    kj_g3_mtx_identity(&s_m.proj);
    kj_g3_mtx_identity(&s_m.pos);
    s_m.proj_stack = s_m.proj;
    for (unsigned i = 0; i < 32; ++i) {
        s_m.pos_stack[i] = s_m.pos;
        s_m.vec_stack[i] = s_m.pos;
    }
    send_mode(2);
    for (unsigned picture = 0; picture < CLIP_PICTURES; ++picture) {
        check_picture(picture);
    }
    /* A picture that stores no new bones: the old slot contents must still
     * produce their old products. */
    send_mode(2);
    for (unsigned slot = 0; slot < 8; ++slot) {
        restore_pos(slot);
        expect_clip("no-store picture restore");
    }
    send_op1(0x50, 0);
    for (unsigned slot = 0; slot < 8; ++slot) {
        restore_pos(slot);
        expect_clip("after no-store picture swap");
    }
    assert(s_checks > 2000u);
    printf("clip memo checks: %u, hash %016llx\n", s_checks, (unsigned long long)s_hash);
    return 0;
}
