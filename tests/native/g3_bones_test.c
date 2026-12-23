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

static void triangle(void) {
    for (unsigned i = 0; i < 3; ++i) {
        const uint32_t xyz[2] = {next() & 0x0fff0fffu, next() & 0x0fffu};
        if ((next() & 1u) != 0) { /* a bone for this vertex alone */
            const unsigned bone = next() % 4u;
            send1(0x14, bone);
            s_model_pos = s_model_stack[bone];
        }
        send(0x23, xyz);
        s_sent[s_sent_count++] = s_model_pos;
        kj_g3_mtx_mul(&s_sent[s_sent_count - 1u], &s_model_pos, &s_model_proj);
    }
}

static void step(void) {
    const unsigned slot = next() % BONES;

    switch (next() % 12u) {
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

int main(void) {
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
    return 0;
}
