/* Ported from unowa tests/host/g3_discard_test.c.
 *
 * A discarded picture must leave the vertex buffers alone.
 *
 * Runs the real geometry engine. A model whose texture coordinates go through
 * the texture matrix is drawn until both buffers hold it. One picture with
 * another matrix is then discarded. The pictures after it use the first matrix
 * again and must show the first coordinates.
 *
 * Exit 0 = pass.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#include SOURCE

void NitroPort_GxFifoWords(const uint32_t *words, size_t count);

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

enum { VERTS = 12, ONE = 0x1000 };

static kj_g3_vertex s_verts[2][KJ_G3_MAX_VERTS];
static uint16_t s_indices[2][KJ_G3_MAX_INDICES];
static uint32_t s_model[4 + VERTS * 4];
static size_t s_model_words;

static void command(uint32_t op, const uint32_t *params, size_t count) {
    uint32_t words[17] = {op};

    for (size_t i = 0; i < count; ++i) {
        words[1 + i] = params[i];
    }
    NitroPort_GxFifoWords(words, 1 + count);
}

static void matrix(uint32_t mode, uint32_t scale_s) {
    const uint32_t m[16] = {scale_s, 0, 0, 0, 0, ONE, 0, 0, 0, 0, ONE, 0, 0, 0, 0, ONE};

    command(0x10, &mode, 1);
    command(0x16, m, 16);
}

static void build_model(void) {
    size_t n = 0;

    s_model[n++] = 0x40;
    s_model[n++] = 0; /* separate triangles */
    for (uint32_t i = 0; i < VERTS; ++i) {
        s_model[n++] = 0x2322; /* TEXCOORD, then VTX_16 */
        s_model[n++] = (16u + i * 16u) | ((i * 32u) << 16);
        s_model[n++] = ((i % 3u) * 0x100u) | (((i % 3u) == 2u ? 0x200u : 0u) << 16);
        s_model[n++] = i;
    }
    s_model[n++] = 0x41;
    s_model_words = n;
}

/* Draws one picture. `next_shown` chooses whether the picture after it is kept. */
static void picture(uint32_t scale_s, bool next_shown) {
    const uint32_t attr = (31u << 16) | 0xC0u;
    const uint32_t tex = (1u << 30) | (3u << 20) | (3u << 23) | (3u << 26);
    const uint32_t swap = 0;

    matrix(0, ONE);
    matrix(3, scale_s);
    matrix(1, ONE);
    command(0x29, &attr, 1);
    command(0x2A, &tex, 1);
    NitroPort_GxFifoWords(s_model, s_model_words);
    kj_g3_set_capture(next_shown);
    command(0x50, &swap, 1);
}

static int check(const char *when, uint32_t scale_s) {
    const kj_g3_frame *f = kj_g3_take_frame();
    int bad = 0;

    if (f == NULL || f->index_count != VERTS) {
        printf("%s: no complete picture\n", when);
        return 1;
    }
    for (uint32_t i = 0; i < VERTS; ++i) {
        const kj_g3_vertex *v = &f->verts[f->indices[i]];
        const int want = (int)((16u + i * 16u) * scale_s / ONE);

        if (v->s != want || v->t != (int)(i * 32u)) {
            printf("%s: vertex %u has %d,%d, not %d,%u\n", when, (unsigned)i, v->s, v->t, want,
                   (unsigned)(i * 32u));
            ++bad;
        }
    }
    return bad;
}

int main(void) {
    const kj_g3_storage storage = {{s_verts[0], s_verts[1]}, {s_indices[0], s_indices[1]}};
    int bad = 0;

    build_model();
    kj_g3_init(&storage);
    kj_g3_set_capture(true);
    for (int i = 0; i < 6; ++i) {
        picture(ONE, true);
        bad += check("before", ONE);
    }
    picture(ONE, false);
    picture(2 * ONE, true); /* discarded */
    for (int i = 0; i < 4; ++i) {
        picture(ONE, true);
        bad += check("after", ONE);
    }
    /* The coordinates do follow the matrix in a picture that is shown. */
    picture(2 * ONE, true);
    bad += check("doubled", 2 * ONE);
    if (bad == 0) {
        printf("PASS g3 discard: discarded picture leaves reused texcoords intact\n");
    }
    return bad != 0;
}
