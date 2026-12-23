/*
 * kj_g3_dl_trust_test.c: a retained display list must never be reported
 * unchanged after a reported write, and an unreported write must be found
 * by the spot check.
 */
#include "kj_g3_dl_trust.h"
#include "nitro_port_gx3d.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define LIST_WORDS 300u
#define MEMORY_WORDS 8192u

static uint32_t s_memory[MEMORY_WORDS];
static uint32_t s_outside[LIST_WORDS];
static unsigned s_logs;

void NitroPort_Log(const char *fmt, ...);

void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
    ++s_logs;
}

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);                           \
            exit(EXIT_FAILURE);                                                                    \
        }                                                                                          \
    } while (0)

static void retain(dl_entry *e, const uint32_t *list) {
    memcpy(e->words, list, LIST_WORDS * 4u);
}

static bool send(dl_entry *e, const uint32_t *list) {
    NitroPort_GxResourceList(list, LIST_WORDS * 4u);
    return kj_g3_dl_content_same(e, list, LIST_WORDS);
}

/* Words the spot check needs to cover the whole list. */
static unsigned sends_until_noticed(dl_entry *e, const uint32_t *list) {
    for (unsigned n = 1; n <= LIST_WORDS; ++n) {
        if (!send(e, list)) {
            return n;
        }
    }
    return 0;
}

int main(void) {
    static uint32_t copy[LIST_WORDS], other_copy[LIST_WORDS];
    dl_entry e = {.words = copy}, other = {.words = other_copy};
    uint32_t *list = s_memory + 1000, *neighbour = s_memory + 5000;
    for (uint32_t i = 0; i < MEMORY_WORDS; ++i) {
        s_memory[i] = i * 2654435761u;
    }

    /* Nothing is trusted before the memory is known. */
    retain(&e, list);
    CHECK(send(&e, list) && e.trust_epoch == 0);
    kj_g3_dl_trust_init(s_memory, sizeof(s_memory));

    /* Lists outside a model, or outside the memory, are never trusted. */
    NitroPort_GxResourceList(neighbour, LIST_WORDS * 4u);
    CHECK(kj_g3_dl_content_same(&e, list, LIST_WORDS) && e.trust_epoch == 0);
    retain(&other, s_outside);
    CHECK(send(&other, s_outside) && other.trust_epoch == 0);

    /* Every word, reported exactly, is noticed on the next send. */
    for (uint32_t i = 0; i < LIST_WORDS; ++i) {
        CHECK(send(&e, list) && e.trust_epoch != 0);
        CHECK(send(&e, list));
        list[i] ^= 1u;
        NitroPort_GxMemoryWritten(&list[i], 4);
        CHECK(!send(&e, list));
        retain(&e, list);
    }
    CHECK(kj_g3_dl_trust_failures() == 0);

    /* Ranges that only reach the list from either side, or cover it all. */
    const struct {
        uint32_t first, count, changed;
    } ranges[] = {
        {0, 1001, 1000}, {1299, 700, 1299}, {0, MEMORY_WORDS, 1150}, {0, 1u << 28, 1010}};
    for (unsigned r = 0; r < sizeof(ranges) / sizeof(ranges[0]); ++r) {
        CHECK(send(&e, list) && e.trust_epoch != 0);
        s_memory[ranges[r].changed] ^= 4u;
        NitroPort_GxMemoryWritten(s_memory + ranges[r].first, ranges[r].count * 4u);
        CHECK(!send(&e, list));
        retain(&e, list);
    }
    CHECK(send(&e, list) && e.trust_epoch != 0);
    list[0] ^= 8u;
    NitroPort_GxMemoryWritten((const uint8_t *)s_memory - 64, 64u + 4001u);
    CHECK(!send(&e, list));
    retain(&e, list);

    /* Writes elsewhere keep the trust; an epoch ends it for every list. */
    retain(&other, neighbour);
    CHECK(send(&e, list) && send(&other, neighbour));
    const uint32_t epoch = e.trust_epoch;
    NitroPort_GxMemoryWritten(s_outside, sizeof(s_outside));
    NitroPort_GxMemoryWritten((const uint8_t *)s_memory - 64, 64);
    NitroPort_GxMemoryWritten(s_memory + MEMORY_WORDS, 64);
    NitroPort_GxMemoryWritten(s_memory + 3000, 400);
    NitroPort_GxMemoryWritten(list, 0);
    CHECK(send(&e, list) && send(&other, neighbour));
    CHECK(e.trust_epoch == epoch && other.trust_epoch == epoch);
    NitroPort_GxMemoryWritten(neighbour, 4);
    CHECK(send(&e, list) && e.trust_epoch != epoch);

    /* An unreported write is found within one pass over the list. */
    for (uint32_t i = 0; i < LIST_WORDS; i += 7) {
        const uint32_t failures = kj_g3_dl_trust_failures();
        CHECK(send(&e, list) && send(&e, list) && e.trust_epoch != 0);
        list[i] ^= 2u;
        const unsigned sends = sends_until_noticed(&e, list);
        CHECK(sends != 0 && sends <= LIST_WORDS / 8u + 2u);
        CHECK(kj_g3_dl_trust_failures() == failures + 1u);
        CHECK(!send(&e, list)); /* still different until retained again */
        retain(&e, list);
    }
    CHECK(s_logs == 8); /* the log is bounded */
    puts("PASS kj_g3_dl_trust: reported writes at once, unreported ones within a pass");
    return EXIT_SUCCESS;
}
