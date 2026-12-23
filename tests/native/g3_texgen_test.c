/* Texgen source capture and leading-state prefix snapshots: a recorded
 * texgen list whose baked texcoord came from a mode-0 TEXCOORD must
 * regenerate that raw texcoord on a texture-matrix hit, not a stale source
 * from an earlier trigger; a mode-0 TEXCOORD before any trigger must still
 * leave the entry bakeable; and a repeated mixed list restores its leading
 * state run from the snapshot instead of re-executing it. White-box: drives
 * the static decoder state directly and asserts the replayed vertex bytes. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include SOURCE
#include "kj_lighting.h"

unsigned char NitroPort_IoReg[0x1000];
void NitroPort_Log(const char *fmt, ...) {
    assert(strstr(fmt, "MISMATCH") == NULL);
}
#ifndef HGSS_PROFILE_OFF
static uint64_t mock_tick;
uint64_t svcGetSystemTick(void) {
    return ++mock_tick;
}
#endif

/* The entry state the surrounding game stream would re-establish before
 * every submission of the same list: only keyed fields need to match. */
static void entry_state(uint32_t tex_param) {
    s_attr_pending = s_attr = 0x001f0000u; /* alpha 31: vertices are kept */
    s_tex_param = tex_param;
    s_tex_pltt = 0;
    s_viewport = 0;
    s_color_gpu = s_color_pending = false;
    s_color = 0x1234u;
    update_color_rgba();
}

static void field_matrices(void) {
    static const uint32_t proj[16] = {
        4096, 0, 0, 0, 0, 4096, 0, 0, 0, 0, (uint32_t)-4096, (uint32_t)-4096, 0, 0, (uint32_t)-8192,
        0,
    };
    execute(0x10, (const uint32_t[]){0});
    execute(0x16, proj);
    execute(0x10, (const uint32_t[]){2});
    execute(0x15, NULL); /* position identity */
}

static void texture_matrix(const uint32_t *m) {
    execute(0x10, (const uint32_t[]){3});
    execute(0x17, m);
}

static uint32_t vertex_st(uint32_t index) {
    execute(0x50, (const uint32_t[]){0});
    const kj_g3_frame *f = kj_g3_take_frame();
    assert(f != NULL && f->vert_count > index);
    return (uint32_t)f->verts[index].s | ((uint32_t)(uint16_t)f->verts[index].t << 16);
}

int main(void) {
    kj_g3_storage storage;
    for (unsigned i = 0; i < 2; ++i) {
        storage.verts[i] = calloc(KJ_G3_MAX_VERTS, sizeof(kj_g3_vertex));
        storage.indices[i] = calloc(KJ_G3_MAX_INDICES, 2);
    }
    kj_g3_init(&storage);
    field_matrices();

    /* A: mode 1 TEXCOORD (pending mode 1), then mode 0 TEXCOORD (the raw that
     * actually produced the baked texcoord), then a vertex. The list restores
     * the entry texture parameter so the next submission is a texm-only hit. */
    uint32_t list[32];
    size_t n = 0;
    list[n++] = 0x40;
    list[n++] = 0;
    list[n++] = 0x2A;
    list[n++] = 1u << 30;
    list[n++] = 0x22;
    list[n++] = 0x11112222u;
    list[n++] = 0x2A;
    list[n++] = 0;
    list[n++] = 0x22;
    list[n++] = 0x33334444u;
    list[n++] = 0x23;
    list[n++] = 0;
    list[n++] = 0;
    list[n++] = 0x41;
    list[n++] = 0x2A;
    list[n++] = 1u << 30;

    const uint32_t texm1[12] = {4096, 0, 0, 0, 4096, 0, 0, 0, 4096, 128, 64, 0};
    const uint32_t texm2[12] = {2048, 512, 0, 128, 4096, 0, 64, 0, 2048, 256, 128, 0};
    const uint32_t texm3[12] = {4096, 0, 256, 0, 2048, 0, 32, 0, 4096, 64, 512, 0};
    entry_state(1u << 30);
    texture_matrix(texm1);
    NitroPort_GxFifoWords(list, n);
    assert(vertex_st(0) == 0x33334444u); /* live decode of the first run */
    entry_state(1u << 30);
    texture_matrix(texm2);
    NitroPort_GxFifoWords(list, n);
    /* A texm-only hit replays from the captured sources. The vertex's baked
     * texcoord came from the mode-0 TEXCOORD, so it must regenerate to the
     * raw bytes above regardless of the current texture matrix. This call
     * also captures the list's leading state run (BEGIN, TEXPARAM). */
    assert(vertex_st(0) == 0x33334444u);
    entry_state(1u << 30);
    texture_matrix(texm3);
    NitroPort_GxFifoWords(list, n);
    /* Third call: the leading state run is an identical prefix, restored
     * from its snapshot instead of re-executed. */
    assert(vertex_st(0) == 0x33334444u);
#ifndef HGSS_PROFILE_OFF
    assert(s_work.prefix_captures >= 1 && s_work.prefix_hits >= 1);
    assert(s_work.prefix_events >= s_work.prefix_hits);
#endif
#if !defined(KJ_DL_NO_CACHE) && !defined(KJ_DL_VERIFY)
    {
        const dl_entry *e = dl_slot(list, (uint32_t)n);
        assert(e != NULL && e->snap != NULL && e->snap->mask != 0 && e->snap->first_tail != 0);
    }
#endif

    /* B: a mode-0 TEXCOORD before any trigger must not poison the entry:
     * its texcoord is the raw bytes, which are capturable. Padded past
     * DL_MIN_WORDS with NOPs so the list is retained at all. */
    size_t m = 0;
    for (unsigned i = 0; i < 4; ++i) {
        list[m++] = 0;
    }
    list[m++] = 0x40;
    list[m++] = 0;
    list[m++] = 0x2A;
    list[m++] = 0;
    list[m++] = 0x22;
    list[m++] = 0x55556666u;
    list[m++] = 0x23;
    list[m++] = 0;
    list[m++] = 0;
    list[m++] = 0x41;
    list[m++] = 0x2A;
    list[m++] = 1u << 30;
    entry_state(1u << 30);
    NitroPort_GxFifoWords(list, m);
    assert(vertex_st(0) == 0x55556666u);
#if !defined(KJ_DL_NO_CACHE) && !defined(KJ_DL_VERIFY)
    const dl_entry *e = dl_slot(list, (uint32_t)m);
    assert(e != NULL && e->recorded && e->texgen_baked);
#endif
    puts("PASS: texgen sources regenerate mode-0 texcoords; no false unbakeable");
    return 0;
}
