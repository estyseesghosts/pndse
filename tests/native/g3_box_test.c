/* Direct box tests (NitroPort_GxBoxTest) against the eight sends they stand
 * for. Both runs make the same random calls; everything the game can read
 * and every picture must match, whatever follows the test: another test, a
 * new global state, a draw that relies on the state, or a result read. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include SOURCE
#include "kj_lighting.h"

unsigned char NitroPort_IoReg[0x1000];

static uint64_t s_hash = 1469598103934665603ull;
static uint32_t s_random = 0x3c6ef372u;

void NitroPort_Log(const char *fmt, ...) {
    assert(strstr(fmt, "MISMATCH") == NULL);
}

static uint32_t next(void) {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random;
}

static void digest(const void *ptr, size_t count) {
    const unsigned char *bytes = ptr;
    while (count-- != 0) {
        s_hash = (s_hash ^ *bytes++) * 1099511628211ull;
    }
}

/* A vertex as it is drawn: the slots its matrix and lighting sit in may
 * differ between runs, what is in them may not. */
static void digest_vertex(const kj_g3_frame *frame, const kj_g3_batch *batch, uint16_t index) {
    kj_g3_vertex v = frame->verts[index];
    if (v.pad & 128u) {
        uint32_t packed;
        int32_t normal[3];
        memcpy(&packed, &v.r, 4);
        kj_lighting_unpack_normal(packed, v.mtx, v.pad, normal);
        const uint16_t color =
            kj_lighting_color(normal, &frame->lighting[frame->vertex_lights[index]]);
        v.r = EXPAND5[color & 31u];
        v.g = EXPAND5[color >> 5 & 31u];
        v.b = EXPAND5[color >> 10 & 31u];
        v.a = frame->vertex_alpha[index];
        v.mtx &= 7u;
    }
    digest(&v.x, 6);
    digest(&v.r, 8);
    digest(&frame->matrices[batch->first_matrix + v.mtx], sizeof(kj_g3_matrix));
}

static uint32_t near_one(void) {
    return 4096u + next() % 512u - 256u;
}

static void make_state(uint32_t *g) {
    size_t n = 0;
    g[n++] = 0x17101610u;
    g[n++] = 0;
    for (unsigned i = 0; i < 16; ++i) {
        g[n++] = i % 5u == 0 ? near_one() : (i == 11 ? (uint32_t)-4096 : 0u);
    }
    g[n++] = 2;
    for (unsigned i = 0; i < 9; ++i) {
        g[n++] = i % 4u == 0 ? near_one() : next() % 1024u - 512u;
    }
    g[n++] = next() % 40960u - 20480u;
    g[n++] = next() % 40960u - 20480u;
    g[n++] = 0u - next() % 81920u;
    g[n++] = 0x32323232u;
    for (unsigned i = 0; i < 4; ++i) {
        g[n++] = (i << 30) | (next() & 0x3fffffffu);
    }
    g[n++] = 0x60293130u;
    g[n++] = next() & 0x7fffffffu;
    g[n++] = next() & 0x7fff7fffu;
    g[n++] = 0x001f008fu;
    g[n++] = 0xbfff0000u;
    g[n++] = 0x33333333u;
    for (unsigned i = 0; i < 4; ++i) {
        g[n++] = (i << 30) | (next() & 0x7fffu);
    }
    g[n++] = 0x002a1b19u;
    const bool turned = (next() & 1u) != 0;
    for (unsigned i = 0; i < 9; ++i) {
        g[n++] = turned ? next() % 8192u - 4096u : (i % 4u == 0 ? 4096u : 0u);
    }
    const bool moved = (next() & 3u) != 0;
    for (unsigned i = 0; i < 3; ++i) {
        g[n++] = moved ? next() % 163840u - 81920u : 0u;
    }
    const bool scaled = (next() & 1u) != 0;
    for (unsigned i = 0; i < 3; ++i) {
        g[n++] = scaled ? next() % 16384u : 4096u;
    }
    g[n++] = 0;
    assert(n == 63);
}

static int ask(bool direct, const uint32_t *state, const uint32_t *scale, const uint32_t *box) {
    if (direct) {
        return NitroPort_GxBoxTest(state, scale, box);
    }
    const uint32_t attr = 0x30C1u, zero = 0, one = 1;
    NitroPort_GxFifoWords(state, 63);
    NitroPort_GxFifoWord(0x11);
    NitroPort_GxFifoWord(0x1B);
    NitroPort_GxFifoWords(scale, 3);
    NitroPort_GxFifoWord(0x29);
    NitroPort_GxFifoWords(&attr, 1);
    NitroPort_GxFifoWord(0x40);
    NitroPort_GxFifoWords(&zero, 1);
    NitroPort_GxFifoWord(0x41);
    NitroPort_GxFifoWord(0x70);
    NitroPort_GxFifoWords(box, 3);
    NitroPort_GxFifoWord(0x12);
    NitroPort_GxFifoWords(&one, 1);
    return (get32(0x600) & 2u) != 0;
}

/* A lit and an unlit triangle, sent as the library sends small commands. */
static void draw(bool direct) {
    const uint32_t words[] = {0x40, 0,          0x21, next() & 0x3fffffffu,
                              0x23, 0,          0,    0x23,
                              4096, 0,          0x20, 0x7fff,
                              0x23, 4096u << 16, 0,   0x41};
    if (!direct) {
        NitroPort_GxFifoWords(words, sizeof(words) / sizeof(words[0]));
        return;
    }
    const uint32_t rest = sizeof(words) / sizeof(words[0]) - 1u;
    if ((words[3] & 1u) != 0) { /* several command words in one send */
        NitroPort_GxCommands(words[0], words + 1, rest);
        return;
    }
    if ((words[3] & 2u) != 0) { /* and one that ends inside a command */
        NitroPort_GxCommands(words[0], words + 1, 5);
        NitroPort_GxCommands(words[6], words + 7, rest - 6u);
        return;
    }
    size_t i = 0;
    while (i < sizeof(words) / sizeof(words[0])) {
        const uint32_t op = words[i++];
        const uint32_t count = (uint32_t)param_count(op);
        NitroPort_GxCommands(op, words + i, count);
        i += count;
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const bool direct = strcmp(argv[1], "direct") == 0;
    kj_g3_storage storage;
    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
        assert(storage.verts[i] != NULL && storage.indices[i] != NULL);
    }
    kj_g3_init(&storage);
    static uint32_t state[64];
    unsigned seen[2] = {0, 0};
    make_state(state);
    for (unsigned picture = 0; picture < 400; ++picture) {
        for (unsigned step = 0; step < 40; ++step) {
            const uint32_t s = next() % 8192u + 1u;
            const uint32_t scale[3] = {s, s, (next() & 1u) != 0 ? s : 4096u};
            const uint32_t box[3] = {next(), next() & 0x3fffffffu, next() & 0x3fff3fffu};
            make_state(state);
            const int visible = ask(direct, state, scale, box);
            ++seen[visible];
            digest(&visible, sizeof(visible));
            switch (next() % 8u) {
            case 0:
                draw(direct);
                break;
            case 1:
                NitroPort_Gx3dSyncResults();
                digest(NitroPort_IoReg + 0x640, 0x64);
                break;
            case 2:
                NitroPort_GxFifoWords(state, 63);
                draw(direct);
                break;
            case 3:
                NitroPort_GxDirectWrite(0x2A, next());
                draw(direct);
                break;
            default:
                break;
            }
            NitroPort_Gx3dRefreshStatus();
            digest(NitroPort_IoReg + 0x600, 8);
        }
        NitroPort_GxDirectWrite(0x50, 0);
        const kj_g3_frame *f = kj_g3_take_frame();
        assert(f != NULL && f->batch_count != 0);
        digest(&f->box_tests, 3 * sizeof(f->box_tests));
        for (uint32_t b = 0; b < f->batch_count; ++b) {
            const kj_g3_batch *batch = &f->batches[b];
            for (uint32_t i = 0; i < batch->index_count; ++i) {
                digest(&batch->poly_attr, 16);
                digest_vertex(f, batch, f->indices[batch->first_index + i]);
            }
        }
    }
    assert(seen[0] > 1000 && seen[1] > 1000);
    printf("%016llx\n", (unsigned long long)s_hash);
    return 0;
}
