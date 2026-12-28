/* translate_rows must accumulate unsigned 64-bit products, like kj_g3_dot4.
 *
 * Four 20.12 products can reach 2^64 in magnitude and overflow a signed
 * int64_t accumulator (undefined behaviour). Unsigned wrapping keeps the low
 * 32 bits of (acc >> 12), which is the exact 20.12 result. This fixture is
 * compiled with UBSan so the signed accumulator fails immediately.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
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

static int32_t oracle(uint32_t px, uint32_t py, uint32_t pz, const kj_g3_mtx *t, int j) {
    uint64_t acc = (uint64_t)((int64_t)(int32_t)px * t->m[0][j]);
    acc += (uint64_t)((int64_t)(int32_t)py * t->m[1][j]);
    acc += (uint64_t)((int64_t)(int32_t)pz * t->m[2][j]);
    acc += (uint64_t)((int64_t)4096 * t->m[3][j]);
    return (int32_t)(uint32_t)(acc >> 12);
}

int main(void) {
    kj_g3_mtx t;
    memset(&t, 0, sizeof(t));
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            t.m[i][j] = INT32_MIN;
        }
    }
    const kj_g3_mtx before = t;
    const uint32_t extreme[3] = {(uint32_t)INT32_MIN, (uint32_t)INT32_MIN, (uint32_t)INT32_MIN};
    translate_rows(&t, extreme);
    for (int j = 0; j < 4; ++j) {
        assert(t.m[3][j] == oracle(extreme[0], extreme[1], extreme[2], &before, j));
    }

    /* Ordinary translation still matches the exact 20.12 value. */
    memset(&t, 0, sizeof(t));
    t.m[0][0] = t.m[1][1] = t.m[2][2] = t.m[3][3] = 4096;
    const uint32_t p[3] = {4096u, (uint32_t)-4096, 8192u};
    translate_rows(&t, p);
    assert(t.m[3][0] == 4096 && t.m[3][1] == -4096 && t.m[3][2] == 8192 && t.m[3][3] == 4096);

    printf("PASS translate_rows: unsigned accumulation without signed overflow\n");
    return 0;
}
