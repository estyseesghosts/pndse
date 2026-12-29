/* Skinned drawing: vertices under matrices restored from the stack, with
 * stores, pushes, pops, matrix changes, new projections, discarded pictures
 * and swaps between them. Every drawn vertex must carry the position matrix
 * in force when it was sent times the projection in force then, both kept
 * here independently of the engine. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include SOURCE

#define PICTURES 600u
#define STEPS 120u
#define BONES 30u
#define MAX_SENT (STEPS * 3u)

unsigned char NitroPort_IoReg[0x1000];
#ifndef HGSS_PROFILE_OFF
static uint64_t mock_tick;
uint64_t svcGetSystemTick(void) {
    return ++mock_tick;
}
#endif

static uint32_t s_random = 0x9e3779b9u;
static kj_g3_mtx s_model_pos, s_model_proj, s_model_stack[32];
static unsigned s_model_sp;
static kj_g3_mtx s_sent[MAX_SENT];
static uint32_t s_sent_count;

void NitroPort_Log(const char *fmt, ...) {
    assert(strstr(fmt, "MISMATCH") == NULL);
}

static uint32_t next(void) {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random;
}

static void send(unsigned op, const uint32_t *words) {
    const uint32_t none = 0;
    NitroPort_GxCommands(op, words != NULL ? words : &none, (uint32_t)param_count(op));
}

static void send1(unsigned op, uint32_t word) {
    send(op, &word);
}

static void load(unsigned mode, kj_g3_mtx *model) {
    uint32_t words[16];

    for (unsigned i = 0; i < 16; ++i) {
        const uint32_t v = (i % 5u == 0 ? 4096u : 0u) + next() % 1024u - 512u;
        words[i] = v;
        model->m[i / 4u][i % 4u] = (int32_t)v;
    }
    send1(0x10, mode);
    send(0x16, words);
    send1(0x10, 2);
}

static void translate(void) {
    const uint32_t t[3] = {next() % 2048u, next() % 2048u, next() % 2048u};

    send(0x1C, t);
    translate_rows(&s_model_pos, t);
}

/* Few factors, so that a bone is scaled by the same ones again, by others,
 * and by one, which changes nothing. */
static void scale(void) {
    static const uint32_t factors[4][3] = {
        {4096, 4096, 4096}, {8192, 8192, 8192}, {8192, 8192, 8192}, {4096, 6144, 2048}};
    const uint32_t *const s = factors[next() % 4u];

    send(0x1B, s);
    scale_rows(&s_model_pos, s);
}

/* The culling planes in use are those of the matrix in force. */
static void check_planes(void) {
#ifdef KJ_G3_CULL
    kj_g3_plane used[4];
    kj_g3_mtx clip;

    cull_planes();
    memcpy(used, s_planes_now, sizeof(used));
    kj_g3_mtx_mul(&clip, &s_model_pos, &s_model_proj);
    prepare_planes(&clip, kj_field_view_current());
    assert(memcmp(used, s_planes, sizeof(used)) == 0);
#endif
}

static void triangle(void) {
    for (unsigned i = 0; i < 3; ++i) {
        const uint32_t xyz[2] = {next() & 0x0fff0fffu, next() & 0x0fffu};
        if ((next() & 1u) != 0) { /* a bone for this vertex alone */
            const unsigned bone = next() % 4u;
            send1(0x14, bone);
            s_model_pos = s_model_stack[bone];
            if ((next() & 1u) != 0) {
                scale();
            }
            if ((next() & 1u) != 0) {
                check_planes();
            }
        }
        send(0x23, xyz);
        s_sent[s_sent_count++] = s_model_pos;
        kj_g3_mtx_mul(&s_sent[s_sent_count - 1u], &s_model_pos, &s_model_proj);
    }
}

static void step(void) {
    const unsigned slot = next() % BONES;

    switch (next() % 14u) {
    case 0:
        load(2, &s_model_pos);
        break;
    case 1:
        translate();
        break;
    case 2:
        load(0, &s_model_proj);
        break;
    case 3:
        send1(0x13, slot);
        s_model_stack[slot] = s_model_pos;
        break;
    case 4:
        if (s_model_sp < 8u) {
            send(0x11, NULL);
            s_model_stack[s_model_sp++] = s_model_pos;
        }
        break;
    case 5:
        if (s_model_sp > 0u) {
            send1(0x12, 1);
            s_model_pos = s_model_stack[--s_model_sp];
        }
        break;
    case 6:
        send1(0x14, slot);
        s_model_pos = s_model_stack[slot];
        break;
    case 7:
        scale();
        break;
    case 8: /* a bone's scaled matrix written over the bone, then scaled again */
        for (unsigned i = 0; i < 2; ++i) {
            static const uint32_t twice[3] = {8192, 8192, 8192};
            send1(0x14, slot);
            s_model_pos = s_model_stack[slot];
            send(0x1B, twice);
            scale_rows(&s_model_pos, twice);
            if (i == 0) {
                send1(0x13, slot);
                s_model_stack[slot] = s_model_pos;
            }
            check_planes();
            send1(0x40, 0);
            triangle();
            send(0x41, NULL);
        }
        break;
    default:
        send1(0x40, 0);
        triangle();
        send(0x41, NULL);
        break;
    }
}

static void check_picture(const kj_g3_frame *f) {
    uint32_t drawn = 0;

    for (uint32_t b = 0; b < f->batch_count; ++b) {
        const kj_g3_batch *batch = &f->batches[b];
        for (uint32_t i = 0; i < batch->index_count; ++i, ++drawn) {
            const kj_g3_vertex *v = &f->verts[f->indices[batch->first_index + i]];
            const kj_g3_matrix *m = &f->matrices[batch->first_matrix + v->mtx];
            assert(drawn < s_sent_count);
            for (unsigned k = 0; k < 16; ++k) {
                const float want = (float)s_sent[drawn].m[k / 4u][k % 4u] * (1.0f / 4096.0f);
                assert(m->m[k / 4u][k % 4u] == want);
            }
        }
    }
    assert(drawn == s_sent_count);
}

/* Recorded skinned strips. The same list pointers are submitted over many
 * pictures while the bone matrices change. Lists cross blocks through
 * MTX_RESTORE and leak strips across the list's end; separate primitives
 * outnumber the palette; pictures move lists wholly outside the view. Every
 * drawn vertex must carry the matrix in force where it was sent, and every
 * unculled triangle must match the live decode in count and order. */
#define SKIN_ATTR 0x001f00c0u
#define SKIN_FILL 15u
#define SKIN_OPEN 6u
#define SKIN_STRIP 32u
#define SKIN_SEP 20u

typedef struct skin_tri {
    kj_g3_mtx m[3];
} skin_tri;

typedef struct skin_tris {
    skin_tri v[256];
    unsigned n;
} skin_tris;

static uint32_t s_fill_words[SKIN_FILL][64];
static size_t s_fill_len[SKIN_FILL];
static uint32_t s_strip_words[512];
static size_t s_strip_len;
static uint32_t s_sep_words[512];
static size_t s_sep_len;
static uint32_t s_open_words[128];
static size_t s_open_len;
static uint32_t s_fixed_words[64];
static size_t s_fixed_len;
static uint32_t s_far_words[64];
static size_t s_far_len;
static uint32_t s_plain_words[64];
static size_t s_plain_len;
static uint32_t s_pair_words[64];
static size_t s_pair_len;
static uint32_t s_strip_bones[SKIN_STRIP];
static uint32_t s_open_bones[SKIN_OPEN];
static unsigned s_skin_checked;

static void skin_identity(kj_g3_mtx *m) {
    memset(m, 0, sizeof(*m));
    for (unsigned i = 0; i < 4; ++i) {
        m->m[i][i] = 4096;
    }
}

static void skin_matrix(unsigned tag, unsigned picture, kj_g3_mtx *m) {
    skin_identity(m);
    m->m[0][0] = 4096 + (int32_t)((tag * 37u + picture * 13u) % 129u) - 64;
    m->m[1][1] = 4096 + (int32_t)((tag * 53u + picture * 17u) % 129u) - 64;
    m->m[2][2] = 4096 + (int32_t)((tag * 71u + picture * 19u) % 129u) - 64;
    m->m[3][0] = (int32_t)((tag * 113u + picture * 23u) % 1024u) - 512;
    m->m[3][1] = (int32_t)((tag * 127u + picture * 29u) % 1024u) - 512;
    m->m[3][2] = (int32_t)((tag * 139u + picture * 31u) % 1024u) - 512;
}

static void skin_far_matrix(unsigned tag, kj_g3_mtx *m) {
    skin_identity(m);
    m->m[3][0] = (int32_t)(14000u + (tag & 7u) * 64u);
    m->m[3][1] = (int32_t)((tag * 17u) % 256u);
}

static bool skin_frame_is(const kj_g3_matrix *got, const kj_g3_mtx *want) {
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            const float f = (float)want->m[i][j] * (1.0f / 4096.0f);
            if (got->m[i][j] != f) {
                return false;
            }
        }
    }
    return true;
}

static void skin_word(uint32_t *w, size_t *n, uint32_t op, const uint32_t *p, unsigned np) {
    w[(*n)++] = op;
    for (unsigned i = 0; i < np; ++i) {
        w[(*n)++] = p[i];
    }
}

static void skin_op0(uint32_t *w, size_t *n, uint32_t op) {
    skin_word(w, n, op, NULL, 0);
}

static void skin_op1(uint32_t *w, size_t *n, uint32_t op, uint32_t value) {
    const uint32_t p = value;
    skin_word(w, n, op, &p, 1);
}

static void skin_vtx_word(uint32_t *w, size_t *n, int16_t x, int16_t y, int16_t z) {
    const uint32_t p[2] = {(uint16_t)x | ((uint32_t)(uint16_t)y << 16), (uint16_t)z};
    skin_word(w, n, 0x23, p, 2);
}

static void skin_header(uint32_t *w, size_t *n, unsigned primitive) {
    skin_op1(w, n, 0x40, primitive);
    skin_op1(w, n, 0x20, 0x7fffu);
    skin_op1(w, n, 0x22, 0);
}

static void skin_build_lists(void) {
    for (unsigned f = 0; f < SKIN_FILL; ++f) {
        uint32_t *w = s_fill_words[f];
        size_t n = 0;
        skin_header(w, &n, 0);
        for (unsigned v = 0; v < 3; ++v) {
            skin_vtx_word(w, &n, (int16_t)((int)f * 40 - 280 + (int)v * 16), (int16_t)(v * 16), 0);
        }
        skin_op1(w, &n, 0x41, 0);
        s_fill_len[f] = n;
    }
    for (unsigned v = 0; v < SKIN_STRIP; ++v) {
        s_strip_bones[v] = v % 8u;
    }
    skin_header(s_strip_words, &s_strip_len, 2);
    for (unsigned v = 0; v < SKIN_STRIP; ++v) {
        skin_op1(s_strip_words, &s_strip_len, 0x14, s_strip_bones[v]);
        skin_vtx_word(s_strip_words, &s_strip_len, (int16_t)((int)(v % 8u) * 96 - 336),
                      (int16_t)((int)(v / 8u) * 96 - 192), 0);
    }
    skin_op1(s_strip_words, &s_strip_len, 0x41, 0);
    skin_header(s_sep_words, &s_sep_len, 0);
    for (unsigned t = 0; t < SKIN_SEP; ++t) {
        skin_op1(s_sep_words, &s_sep_len, 0x14, 8u + t);
        for (unsigned v = 0; v < 3; ++v) {
            skin_vtx_word(s_sep_words, &s_sep_len, (int16_t)((int)t * 24 - 240),
                          (int16_t)((int)v * 64 - 64), 0);
        }
    }
    skin_op1(s_sep_words, &s_sep_len, 0x41, 0);
    static const uint32_t open_bones[SKIN_OPEN] = {28, 29, 30, 28, 29, 30};
    memcpy(s_open_bones, open_bones, sizeof(open_bones));
    skin_header(s_open_words, &s_open_len, 2);
    for (unsigned v = 0; v < SKIN_OPEN; ++v) {
        skin_op1(s_open_words, &s_open_len, 0x14, s_open_bones[v]);
        skin_vtx_word(s_open_words, &s_open_len, (int16_t)((int)v * 80 - 200),
                      (int16_t)((int)v * 40 - 100), 0);
    }
    skin_header(s_fixed_words, &s_fixed_len, 2);
    skin_vtx_word(s_fixed_words, &s_fixed_len, 128, 0, 0);
    skin_vtx_word(s_fixed_words, &s_fixed_len, 0, 128, 0);
    skin_op1(s_fixed_words, &s_fixed_len, 0x29, SKIN_ATTR);
    skin_vtx_word(s_fixed_words, &s_fixed_len, 12000, 0, 0);
    skin_op1(s_fixed_words, &s_fixed_len, 0x29, SKIN_ATTR);
    skin_vtx_word(s_fixed_words, &s_fixed_len, 12000, 128, 0);
    skin_op1(s_fixed_words, &s_fixed_len, 0x41, 0);
    skin_header(s_far_words, &s_far_len, 2);
    skin_vtx_word(s_far_words, &s_far_len, 12000, 0, 0);
    skin_vtx_word(s_far_words, &s_far_len, 12000, 128, 0);
    skin_op1(s_far_words, &s_far_len, 0x29, SKIN_ATTR);
    skin_vtx_word(s_far_words, &s_far_len, 12000, 256, 0);
    skin_op1(s_far_words, &s_far_len, 0x29, SKIN_ATTR);
    skin_vtx_word(s_far_words, &s_far_len, 12000, 384, 0);
    skin_op1(s_far_words, &s_far_len, 0x41, 0);
    skin_header(s_plain_words, &s_plain_len, 0);
    for (unsigned v = 0; v < 3; ++v) {
        skin_vtx_word(s_plain_words, &s_plain_len, (int16_t)((int)v * 96 - 96),
                      (int16_t)((int)v * 32 - 32), 0);
    }
    skin_op1(s_plain_words, &s_plain_len, 0x41, 0);
    skin_header(s_pair_words, &s_pair_len, 2);
    skin_op1(s_pair_words, &s_pair_len, 0x14, 0);
    for (unsigned v = 0; v < 4; ++v) {
        skin_vtx_word(s_pair_words, &s_pair_len, (int16_t)((int)v * 80 - 120),
                      (int16_t)((int)v * 24 - 36), 0);
    }
    skin_op1(s_pair_words, &s_pair_len, 0x14, 30);
    for (unsigned v = 4; v < 6; ++v) {
        skin_vtx_word(s_pair_words, &s_pair_len, (int16_t)((int)v * 72 - 216),
                      (int16_t)((int)v * 20 - 60), 0);
    }
    skin_op1(s_pair_words, &s_pair_len, 0x41, 0);
}

static void skin_store_bones(unsigned picture) {
    send1(0x10, 2);
    for (unsigned slot = 0; slot < 32; ++slot) {
        kj_g3_mtx m;
        skin_matrix(slot, picture, &m);
        uint32_t words[16];
        for (unsigned i = 0; i < 16; ++i) {
            words[i] = (uint32_t)m.m[i / 4][i % 4];
        }
        send(0x16, words);
        send1(0x13, slot);
    }
}

static void skin_set_pos(const kj_g3_mtx *m) {
    uint32_t words[16];
    send1(0x10, 2);
    for (unsigned i = 0; i < 16; ++i) {
        words[i] = (uint32_t)m->m[i / 4][i % 4];
    }
    send(0x16, words);
}

static void skin_prep_list(void) {
    uint32_t zero[2] = {0, 0};
    send(0x23, zero);
}

static void skin_send_vtx(int16_t x, int16_t y, int16_t z) {
    const uint32_t p[2] = {(uint16_t)x | ((uint32_t)(uint16_t)y << 16), (uint16_t)z};
    send(0x23, p);
}

static void skin_push(skin_tris *t, const kj_g3_mtx *a, const kj_g3_mtx *b, const kj_g3_mtx *c) {
    assert(t->n < 256u);
    t->v[t->n].m[0] = *a;
    t->v[t->n].m[1] = *b;
    t->v[t->n].m[2] = *c;
    ++t->n;
}

static void skin_expect_strip(skin_tris *t, const kj_g3_mtx *mats, unsigned count) {
    for (unsigned k = 2; k < count; ++k) {
        if ((k & 1u) == 0) {
            skin_push(t, &mats[k - 2], &mats[k - 1], &mats[k]);
        } else {
            skin_push(t, &mats[k - 1], &mats[k - 2], &mats[k]);
        }
    }
}

static void skin_check_frame(const kj_g3_frame *f, const skin_tris *exp, const kj_g3_mtx *skip,
                             bool skip_on) {
    unsigned seen = 0;

    assert(f != NULL && f->dropped_verts == 0);
    for (uint32_t b = 0; b < f->batch_count; ++b) {
        const kj_g3_batch *batch = &f->batches[b];
        assert(batch->first_index + batch->index_count <= f->index_count);
        for (uint32_t i = 0; i + 2 < batch->index_count; i += 3) {
            const kj_g3_matrix *ms[3];
            for (unsigned k = 0; k < 3; ++k) {
                const uint32_t abs = batch->first_index + i + k;
                assert(f->indices[abs] < f->vert_count);
                const kj_g3_vertex *v = &f->verts[f->indices[abs]];
                assert(v->mtx < batch->matrix_count);
                assert(batch->first_matrix + v->mtx < f->matrix_count);
                ms[k] = &f->matrices[batch->first_matrix + v->mtx];
            }
            if (skip_on && skin_frame_is(ms[0], skip) && skin_frame_is(ms[1], skip) &&
                skin_frame_is(ms[2], skip)) {
                continue;
            }
            assert(seen < exp->n);
            for (unsigned k = 0; k < 3; ++k) {
                assert(skin_frame_is(ms[k], &exp->v[seen].m[k]));
            }
            ++seen;
        }
    }
    assert(seen == exp->n);
    s_skin_checked += seen;
}

static void skin_phase_main(void) {
    for (unsigned picture = 0; picture < 16; ++picture) {
        skin_tris exp;
        exp.n = 0;
        skin_store_bones(picture);
        for (unsigned f = 0; f < SKIN_FILL; ++f) {
            kj_g3_mtx m;
            skin_matrix(100u + f, picture, &m);
            skin_set_pos(&m);
            skin_prep_list();
            NitroPort_GxFifoWords(s_fill_words[f], s_fill_len[f]);
            skin_push(&exp, &m, &m, &m);
        }
        skin_prep_list();
        NitroPort_GxFifoWords(s_strip_words, s_strip_len);
        kj_g3_mtx mats[SKIN_STRIP];
        for (unsigned v = 0; v < SKIN_STRIP; ++v) {
            skin_matrix(s_strip_bones[v], picture, &mats[v]);
        }
        skin_expect_strip(&exp, mats, SKIN_STRIP);
        skin_prep_list();
        NitroPort_GxFifoWords(s_sep_words, s_sep_len);
        for (unsigned t = 0; t < SKIN_SEP; ++t) {
            kj_g3_mtx m;
            skin_matrix(8u + t, picture, &m);
            skin_push(&exp, &m, &m, &m);
        }
        skin_prep_list();
        NitroPort_GxFifoWords(s_open_words, s_open_len);
        kj_g3_mtx open_mats[SKIN_OPEN + 2];
        for (unsigned v = 0; v < SKIN_OPEN; ++v) {
            skin_matrix(s_open_bones[v], picture, &open_mats[v]);
        }
        send1(0x10, 2);
        for (unsigned c = 0; c < 2; ++c) {
            const unsigned bone = c == 0 ? 29u : 30u;
            send1(0x14, bone);
            skin_matrix(bone, picture, &open_mats[SKIN_OPEN + c]);
            skin_send_vtx((int16_t)(c * 48 - 24), 64, 0);
        }
        skin_expect_strip(&exp, open_mats, SKIN_OPEN + 2);
        send1(0x41, 0);
        send1(0x50, 0);
        skin_check_frame(kj_g3_take_frame(), &exp, NULL, false);
    }
}

static void skin_phase_cull(void) {
    const kj_g3_frame *last = NULL;
    kj_g3_mtx last_far;

    skin_far_matrix(0, &last_far);
    for (unsigned picture = 0; picture < 12; ++picture) {
        skin_tris exp;
        exp.n = 0;
        kj_g3_mtx fixed, far;
        skin_matrix(300u, picture, &fixed);
        skin_far_matrix(picture, &far);
        skin_set_pos(&fixed);
        skin_prep_list();
        NitroPort_GxFifoWords(s_fixed_words, s_fixed_len);
        kj_g3_mtx fixed_mats[4] = {fixed, fixed, fixed, fixed};
        skin_expect_strip(&exp, fixed_mats, 4);
        skin_set_pos(&far);
        skin_prep_list();
        NitroPort_GxFifoWords(s_far_words, s_far_len);
        send1(0x50, 0);
        last = kj_g3_take_frame();
        skin_check_frame(last, &exp, &far, true);
        last_far = far;
    }
#if defined(KJ_DL_CACHE) && !defined(KJ_DL_NO_CACHE) && !defined(KJ_DL_VERIFY) &&                  \
    !defined(KJ_G3_NO_CULL)
    const dl_entry *ef = dl_slot(s_far_words, (uint32_t)s_far_len);
    if (ef != NULL && ef->recorded && !ef->never) {
        for (uint32_t b = 0; b < last->batch_count; ++b) {
            const kj_g3_batch *batch = &last->batches[b];
            for (uint32_t i = 0; i + 2 < batch->index_count; i += 3) {
                const kj_g3_matrix *ms[3];
                for (unsigned k = 0; k < 3; ++k) {
                    const kj_g3_vertex *v = &last->verts[last->indices[batch->first_index + i + k]];
                    ms[k] = &last->matrices[batch->first_matrix + v->mtx];
                }
                assert(!(skin_frame_is(ms[0], &last_far) && skin_frame_is(ms[1], &last_far) &&
                         skin_frame_is(ms[2], &last_far)));
            }
        }
    }
#else
    (void)last;
    (void)last_far;
#endif
}

static void skin_phase_reuse(void) {
    for (unsigned picture = 0; picture < 16; ++picture) {
        skin_tris exp;
        exp.n = 0;
        skin_store_bones(picture);
        kj_g3_mtx a, z, p;
        skin_matrix(0, picture, &a);
        skin_matrix(30, picture, &z);
        const bool p_visible = ((picture / 2u) & 1u) == 0;
        if (p_visible) {
            skin_matrix(200, picture, &p);
        }
        send1(0x10, 2);
        send1(0x14, 30);
        skin_prep_list();
        NitroPort_GxFifoWords(s_plain_words, s_plain_len);
        skin_push(&exp, &z, &z, &z);
        if (p_visible) {
            skin_set_pos(&p);
            skin_prep_list();
            NitroPort_GxFifoWords(s_plain_words, s_plain_len);
            skin_push(&exp, &p, &p, &p);
        }
        skin_prep_list();
        NitroPort_GxFifoWords(s_pair_words, s_pair_len);
        const kj_g3_mtx pair[6] = {a, a, a, a, z, z};
        skin_expect_strip(&exp, pair, 6);
        send1(0x50, 0);
        skin_check_frame(kj_g3_take_frame(), &exp, NULL, false);
    }
}

static void skin_run_phases(bool require_replay) {
#ifndef HGSS_PROFILE_OFF
    const uint32_t hits0 = s_dl_hits;
#endif

    skin_build_lists();
    send1(0x10, 0);
    kj_g3_mtx identity;
    skin_identity(&identity);
    uint32_t identity_words[16];
    for (unsigned i = 0; i < 16; ++i) {
        identity_words[i] = (uint32_t)identity.m[i / 4][i % 4];
    }
    send(0x16, identity_words);
    send1(0x29, SKIN_ATTR);
    send1(0x40, 0);
    send1(0x41, 0);
    skin_phase_main();
    skin_phase_cull();
    skin_phase_reuse();
    printf("skin checks: %lu triangles\n", (unsigned long)s_skin_checked);
    if (require_replay) {
#if defined(KJ_DL_CACHE) && !defined(KJ_DL_NO_CACHE) && !defined(KJ_DL_VERIFY)
        const struct {
            const uint32_t *words;
            size_t count;
        } recorded[] = {
            {s_strip_words, s_strip_len}, {s_sep_words, s_sep_len}, {s_open_words, s_open_len},
            {s_fixed_words, s_fixed_len}, {s_far_words, s_far_len}, {s_plain_words, s_plain_len},
            {s_pair_words, s_pair_len},
        };
        for (unsigned i = 0; i < sizeof(recorded) / sizeof(recorded[0]); ++i) {
            const dl_entry *e = dl_slot(recorded[i].words, (uint32_t)recorded[i].count);
            assert(e != NULL && e->recorded && !e->never);
        }
        const dl_entry *strip = dl_slot(s_strip_words, (uint32_t)s_strip_len);
        assert(strip->nblocks == SKIN_STRIP);
        assert(strip->blocks[0].run_blocks == SKIN_STRIP);
        assert(strip->blocks[0].run_matrices == 8);
        const dl_entry *pair = dl_slot(s_pair_words, (uint32_t)s_pair_len);
        assert(pair->blocks[0].run_blocks == 2);
#ifndef HGSS_PROFILE_OFF
        assert(s_dl_hits > hits0);
#endif
#endif
    }
}

int main(int argc, char **argv) {
    const bool require_replay = argc > 1 && strcmp(argv[1], "replay") == 0;
    kj_g3_storage storage;
    uint32_t checked = 0, matrices = 0;

    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
        assert(storage.verts[i] != NULL && storage.indices[i] != NULL);
    }
    kj_g3_init(&storage);
    send1(0x29, 0x001f00c0u);
    load(0, &s_model_proj);
    load(2, &s_model_pos);
    for (unsigned i = 0; i < 32; ++i) {
        send1(0x13, i);
        s_model_stack[i] = s_model_pos;
        translate();
    }
    bool capture = true;
    for (unsigned picture = 0; picture < PICTURES; ++picture) {
        s_sent_count = 0;
        for (unsigned i = 0; i < STEPS; ++i) {
            step();
        }
        send1(0x50, 0);
        if (capture) {
            const kj_g3_frame *f = kj_g3_take_frame();
            assert(f != NULL && f->dropped_verts == 0);
            check_picture(f);
            checked += s_sent_count;
            matrices += f->matrix_count;
        }
        capture = next() % 4u != 0;
        kj_g3_set_capture(capture);
    }
    assert(checked > 10000u);
    printf("%lu vertices, %lu matrices\n", (unsigned long)checked, (unsigned long)matrices);
    skin_run_phases(require_replay);
    return 0;
}
