/* Shaped like the title's 189-vertex quad strip over 22 bone matrices: an
 * unlit strip whose palette exceeds 16 while the live path rotates batches.
 * Every drawn vertex must carry the matrix in force when that strip vertex was
 * sent, modelled here independently, and cached/verify/uncached output must
 * agree. In cached mode the list must record with cross-batch imports. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include SOURCE

#define IMP_VERTS 189u
#define IMP_BONES 22u
#define IMP_PICS 6u
#define IMP_ATTR 0x001f00c0u
#define IMP_TRIS (((IMP_VERTS - 3u) / 2u) * 2u)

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

static kj_g3_mtx s_model_proj;
static uint32_t s_words[1024];
static size_t s_len;

static void imp_word(uint32_t op, const uint32_t *p, unsigned np) {
    s_words[s_len++] = op;
    for (unsigned i = 0; i < np; ++i) {
        s_words[s_len++] = p[i];
    }
}

static void imp_op1(uint32_t op, uint32_t value) {
    const uint32_t p = value;
    imp_word(op, &p, 1);
}

static void imp_vtx(int16_t x, int16_t y, int16_t z) {
    const uint32_t p[2] = {(uint16_t)x | ((uint32_t)(uint16_t)y << 16), (uint16_t)z};
    imp_word(0x23, p, 2);
}

static void imp_send(unsigned op, const uint32_t *words) {
    const uint32_t none = 0;
    NitroPort_GxCommands(op, words != NULL ? words : &none, (uint32_t)param_count(op));
}

static void imp_send1(unsigned op, uint32_t value) {
    const uint32_t p = value;
    imp_send(op, &p);
}

static void imp_identity(kj_g3_mtx *m) {
    memset(m, 0, sizeof(*m));
    for (unsigned i = 0; i < 4; ++i) {
        m->m[i][i] = 4096;
    }
}

static void imp_matrix(unsigned bone, unsigned picture, kj_g3_mtx *m) {
    imp_identity(m);
    m->m[0][0] = 4096 + (int32_t)((bone * 37u + picture * 13u) % 129u) - 64;
    m->m[1][1] = 4096 + (int32_t)((bone * 53u + picture * 17u) % 129u) - 64;
    m->m[2][2] = 4096 + (int32_t)((bone * 71u + picture * 19u) % 129u) - 64;
    m->m[3][0] = (int32_t)((bone * 113u + picture * 23u) % 1024u) - 512;
    m->m[3][1] = (int32_t)((bone * 127u + picture * 29u) % 1024u) - 512;
    m->m[3][2] = (int32_t)((bone * 139u + picture * 31u) % 1024u) - 512;
}

static bool imp_frame_is(const kj_g3_matrix *got, const kj_g3_mtx *want) {
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            if (got->m[i][j] != (float)want->m[i][j] * (1.0f / 4096.0f)) {
                return false;
            }
        }
    }
    return true;
}

static void imp_build_list(void) {
    imp_op1(0x40, 3); /* quad strip */
    imp_op1(0x20, 0x7fffu);
    imp_op1(0x22, 0);
    for (unsigned v = 0; v < IMP_VERTS; ++v) {
        imp_op1(0x14, v % IMP_BONES);
        imp_vtx((int16_t)((int)(v % 16u) * 32 - 240), (int16_t)((int)(v / 16u) * 24 - 144),
                (int16_t)((int)(v % 5u) * 8));
    }
    imp_op1(0x41, 0);
}

static void imp_store_bones(unsigned picture) {
    imp_send1(0x10, 2);
    for (unsigned bone = 0; bone < IMP_BONES; ++bone) {
        kj_g3_mtx m;
        uint32_t words[16];
        imp_matrix(bone, picture, &m);
        for (unsigned i = 0; i < 16; ++i) {
            words[i] = (uint32_t)m.m[i / 4u][i % 4u];
        }
        imp_send(0x16, words);
        imp_send1(0x13, bone);
    }
}

static uint64_t imp_mix(uint64_t h, const void *p, size_t n) {
    const unsigned char *bytes = p;
    for (size_t i = 0; i < n; ++i) {
        h = (h ^ bytes[i]) * 1099511628211ull;
    }
    return h;
}

static uint64_t imp_digest_vertex(uint64_t h, const kj_g3_vertex *v, const kj_g3_matrix *matrix) {
    const int16_t xyz[3] = {v->x, v->y, v->z};
    const uint8_t rgba[4] = {v->r, v->g, v->b, v->a};
    const int16_t st[2] = {v->s, v->t};

    h = imp_mix(h, xyz, sizeof(xyz));
    h = imp_mix(h, rgba, sizeof(rgba));
    h = imp_mix(h, st, sizeof(st));
    return imp_mix(h, matrix, sizeof(*matrix));
}

static uint64_t imp_check(const kj_g3_frame *f, const kj_g3_mtx bones[IMP_BONES], uint64_t h) {
    unsigned tri = 0;

    assert(f != NULL && f->dropped_verts == 0);
    for (uint32_t b = 0; b < f->batch_count; ++b) {
        const kj_g3_batch *batch = &f->batches[b];
        assert(batch->first_index + batch->index_count <= f->index_count);
        assert(batch->index_count % 3u == 0u);
        for (uint32_t i = 0; i + 2 < batch->index_count; i += 3) {
            const unsigned q = tri / 2u;
            unsigned verts[3];
            if ((tri & 1u) == 0u) {
                verts[0] = 2u * q;
                verts[1] = 2u * q + 1u;
                verts[2] = 2u * q + 3u;
            } else {
                verts[0] = 2u * q;
                verts[1] = 2u * q + 3u;
                verts[2] = 2u * q + 2u;
            }
            for (unsigned k = 0; k < 3; ++k) {
                const uint32_t abs = batch->first_index + i + k;
                assert(tri < IMP_TRIS && abs < f->index_count);
                assert(f->indices[abs] < f->vert_count);
                const kj_g3_vertex *v = &f->verts[f->indices[abs]];
                assert(v->mtx < batch->matrix_count);
                assert(batch->first_matrix + v->mtx < f->matrix_count);
                const kj_g3_matrix *m = &f->matrices[batch->first_matrix + v->mtx];
                kj_g3_mtx want;
                assert(verts[k] < IMP_VERTS);
                kj_g3_mtx_mul(&want, &bones[verts[k] % IMP_BONES], &s_model_proj);
                assert(imp_frame_is(m, &want));
                h = imp_digest_vertex(h, v, m);
            }
            ++tri;
        }
    }
    assert(tri == IMP_TRIS);
    return h;
}

int main(int argc, char **argv) {
    const bool expect = argc > 1 && strcmp(argv[1], "expect") == 0;
    kj_g3_storage storage;
    uint64_t hash = 1469598103934665603ull;
    uint32_t identity_words[16];

    (void)expect;
    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
        assert(storage.verts[i] != NULL && storage.indices[i] != NULL);
    }
    kj_g3_init(&storage);
    imp_build_list();
    imp_identity(&s_model_proj);
    for (unsigned i = 0; i < 16; ++i) {
        identity_words[i] = (uint32_t)s_model_proj.m[i / 4u][i % 4u];
    }
    imp_send1(0x10, 0);
    imp_send(0x16, identity_words);
    imp_send1(0x29, IMP_ATTR);
    for (unsigned picture = 0; picture < IMP_PICS; ++picture) {
        kj_g3_mtx bones[IMP_BONES];
        for (unsigned bone = 0; bone < IMP_BONES; ++bone) {
            imp_matrix(bone, picture, &bones[bone]);
        }
        imp_store_bones(picture);
        NitroPort_GxFifoWords(s_words, s_len);
        imp_send1(0x50, 0);
        hash = imp_check(kj_g3_take_frame(), bones, hash);
    }
#if defined(KJ_DL_CACHE) && !defined(KJ_DL_NO_CACHE)
    if (expect) {
        const dl_entry *e = dl_slot(s_words, (uint32_t)s_len);
        assert(e != NULL && e->recorded && !e->never);
#ifdef DL_MAX_IMPORTS
        const dl_block *first = &e->blocks[0];
        assert(e->nblocks == IMP_VERTS);
        assert(e->nimports > 0);
        assert((uint32_t)first->run_blocks + 1u == e->nblocks);
        assert(first->run_batches >= 2);
        assert(first->run_batches <= first->run_blocks);
        assert(first->run_matrices <= KJ_G3_PALETTE);
        assert(first->run_palette >= first->run_matrices);
        unsigned segments = 0, need_sum = 0, max_need = 0, imported_blocks = 0;
        uint16_t prev_seq = 0;
        for (uint32_t b = 0; b < first->run_blocks; ++b) {
            const dl_block *bl = &e->blocks[b];
            assert(bl->batch_seq < first->run_batches);
            if (b == 0) {
                assert(bl->batch_seq == 0 && bl->run_blocks == first->run_blocks);
            } else {
                assert(bl->batch_seq >= prev_seq);
                assert(bl->run_blocks == 0);
            }
            if (b == 0 || bl->batch_seq != prev_seq) {
                assert(bl->segment_need != 0 && bl->segment_need <= KJ_G3_PALETTE);
                need_sum += bl->segment_need;
                if (bl->segment_need > max_need) {
                    max_need = bl->segment_need;
                }
                ++segments;
            } else {
                assert(bl->segment_need == 0);
            }
            prev_seq = bl->batch_seq;
            if (bl->nimports == 0) {
                continue;
            }
            ++imported_blocks;
            assert((uint32_t)bl->first_import + bl->nimports <= e->nimports);
            for (uint32_t k = 0; k < bl->nimports; ++k) {
                const dl_import *imp = &e->imports[bl->first_import + k];
                assert(imp->dest_vert < bl->nverts);
                assert(imp->source_block < b);
                assert(imp->source_vert < bl->first_vert);
                assert(imp->source_seg < bl->batch_seq);
                assert(imp->source_vert >= e->blocks[imp->source_block].first_vert);
                assert(imp->source_vert < e->blocks[imp->source_block].first_vert +
                                              e->blocks[imp->source_block].nverts);
            }
        }
        assert(segments == first->run_batches);
        assert(max_need == first->run_matrices);
        assert(need_sum == first->run_palette);
        assert(imported_blocks != 0);
        assert(e->blocks[first->run_blocks].run_blocks == 1);
#endif
#ifndef HGSS_PROFILE_OFF
        assert(s_dl_hits > 0u);
#endif
    }
#else
    (void)expect;
#endif
    printf("import checks: %lu triangles, %lu vertices/picture, hash %016llx\n",
           (unsigned long)IMP_TRIS, (unsigned long)(IMP_TRIS * 3u), (unsigned long long)hash);
    return 0;
}
