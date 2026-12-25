/* A strip that overflows the palette mid-primitive makes the live path copy
 * earlier strip vertices into the new batch with their own matrices. The
 * recording keeps those copies as cross-batch imports and replays the run
 * across two batch segments. Every drawn vertex must carry the matrix in
 * force where it was sent. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include SOURCE

#define LC_ATTR 0x001f00c0u
#define LC_PICS 8u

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

static uint32_t s_words[512];
static size_t s_len;
static unsigned s_checked;

#define LC_STORE 32u
#define LC_STRIP 17u
#define LC_TRIS 30u

static void lc_word(uint32_t op, const uint32_t *p, unsigned np) {
    s_words[s_len++] = op;
    for (unsigned i = 0; i < np; ++i) {
        s_words[s_len++] = p[i];
    }
}

static void lc_op1(uint32_t op, uint32_t v) {
    lc_word(op, &v, 1);
}

static void lc_vtx(int16_t x, int16_t y) {
    const uint32_t p[2] = {(uint16_t)x | ((uint32_t)(uint16_t)y << 16), 0};
    lc_word(0x23, p, 2);
}

static void lc_send(unsigned op, const uint32_t *words) {
    const uint32_t none = 0;
    NitroPort_GxCommands(op, words != NULL ? words : &none, (uint32_t)param_count(op));
}

static void lc_send1(uint32_t op, uint32_t value) {
    lc_send(op, &value);
}

static void lc_build(void) {
    lc_op1(0x40, 0);
    lc_op1(0x20, 0x7fffu);
    lc_op1(0x22, 0);
    for (unsigned t = 0; t < 15; ++t) {
        lc_op1(0x14, t);
        for (unsigned v = 0; v < 3; ++v) {
            lc_vtx((int16_t)((int)t * 16 - 120), (int16_t)((int)v * 16 - 16));
        }
    }
    lc_op1(0x41, 0);
    lc_op1(0x40, 2);
    for (unsigned t = 0; t < LC_STRIP; ++t) {
        lc_op1(0x14, 15u + t);
        lc_vtx((int16_t)((int)t * 16 - 128), -32);
    }
    lc_op1(0x41, 0);
}

static void lc_matrix(unsigned tag, unsigned pic, kj_g3_mtx *m) {
    memset(m, 0, sizeof(*m));
    m->m[0][0] = m->m[1][1] = m->m[2][2] = m->m[3][3] = 4096;
    m->m[0][0] += (int32_t)((tag * 11u + pic * 7u) % 65u) - 32;
    m->m[1][1] += (int32_t)((tag * 13u + pic * 5u) % 65u) - 32;
    m->m[3][0] = (int32_t)((tag * 29u + pic * 17u) % 256u) - 128;
    m->m[3][1] = (int32_t)((tag * 31u + pic * 19u) % 256u) - 128;
}

static bool lc_frame_is(const kj_g3_matrix *got, const kj_g3_mtx *want) {
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            if (got->m[i][j] != (float)want->m[i][j] * (1.0f / 4096.0f)) {
                return false;
            }
        }
    }
    return true;
}

static void lc_want_tri(unsigned tri, unsigned want[3]) {
    if (tri < 15u) {
        want[0] = want[1] = want[2] = tri;
        return;
    }
    const unsigned k = 2u + (tri - 15u);
    const unsigned tag = 15u + k;
    if ((k & 1u) == 0u) {
        want[0] = tag - 2u;
        want[1] = tag - 1u;
        want[2] = tag;
    } else {
        want[0] = tag - 1u;
        want[1] = tag - 2u;
        want[2] = tag;
    }
}

static void lc_check(const kj_g3_frame *f, const kj_g3_mtx *mats) {
    unsigned tri = 0;

    assert(f != NULL && f->dropped_verts == 0);
    for (uint32_t b = 0; b < f->batch_count; ++b) {
        const kj_g3_batch *batch = &f->batches[b];
        assert(batch->index_count % 3u == 0u);
        for (uint32_t i = 0; i + 2 < batch->index_count; i += 3) {
            unsigned want[3];
            assert(tri < LC_TRIS);
            lc_want_tri(tri, want);
            for (unsigned k = 0; k < 3; ++k) {
                const kj_g3_vertex *v = &f->verts[f->indices[batch->first_index + i + k]];
                assert(v->mtx < batch->matrix_count);
                assert(batch->first_matrix + v->mtx < f->matrix_count);
                const kj_g3_matrix *got = &f->matrices[batch->first_matrix + v->mtx];
                assert(lc_frame_is(got, &mats[want[k]]));
            }
            ++tri;
        }
    }
    assert(tri == LC_TRIS);
    s_checked += tri;
}

int main(void) {
    kj_g3_storage storage;
    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
        assert(storage.verts[i] != NULL && storage.indices[i] != NULL);
    }
    kj_g3_init(&storage);
    lc_build();
    lc_send1(0x10, 0);
    uint32_t proj[16] = {0};
    proj[0] = proj[5] = proj[10] = proj[15] = 4096;
    lc_send(0x16, proj);
    lc_send1(0x29, LC_ATTR);
    lc_send1(0x40, 0);
    lc_send1(0x41, 0);
    for (unsigned pic = 0; pic < LC_PICS; ++pic) {
        kj_g3_mtx mats[LC_STORE];
        lc_send1(0x10, 2);
        for (unsigned slot = 0; slot < LC_STORE; ++slot) {
            lc_matrix(slot, pic, &mats[slot]);
            uint32_t words[16];
            for (unsigned i = 0; i < 16; ++i) {
                words[i] = (uint32_t)mats[slot].m[i / 4][i % 4];
            }
            lc_send(0x16, words);
            lc_send1(0x13, slot);
        }
        const uint32_t zero[2] = {0, 0};
        lc_send(0x23, zero); /* fixed entry coord before each list */
        NitroPort_GxFifoWords(s_words, s_len);
        lc_send1(0x50, 0);
        lc_check(kj_g3_take_frame(), mats);
    }
#if defined(KJ_DL_CACHE) && !defined(KJ_DL_NO_CACHE)
    const dl_entry *e = dl_slot(s_words, (uint32_t)s_len);
    assert(e != NULL && e->recorded && !e->never);
#ifdef DL_MAX_IMPORTS
    assert(e->nimports > 0);
    {
        unsigned runs = 0, with_imports = 0, multi_batch = 0;
        for (uint32_t b = 0; b < e->nblocks; ++b) {
            const dl_block *bl = &e->blocks[b];
            if (bl->run_blocks <= 1u) {
                continue;
            }
            ++runs;
            assert(bl->run_batches >= 2);
            if (bl->run_batches >= 2) {
                ++multi_batch;
            }
            for (uint32_t j = 0; j < bl->run_blocks; ++j) {
                if (e->blocks[b + j].nimports != 0) {
                    with_imports = 1;
                }
            }
        }
        assert(runs != 0 && with_imports != 0 && multi_batch != 0);
    }
#ifndef HGSS_PROFILE_OFF
    assert(s_dl_hits > 0u);
#endif
#endif
#endif
    printf("local copy checks: %lu triangles\n", (unsigned long)s_checked);
    return 0;
}
