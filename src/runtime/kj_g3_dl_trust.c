/*
 * kj_g3_dl_trust.c: see kj_g3_dl_trust.h.
 *
 * The watched memory is divided into 1 KiB units. Granting trust marks the
 * list's units; a reported write that meets a marked unit starts a new epoch
 * and clears the marks, so every list is compared in full once more. A list
 * is trusted only while its epoch is the current one.
 */
#include "kj_g3_dl_trust.h"

#include "kj_bytes.h"
#include "nitro_port_gx3d.h"

#define TRUST_UNIT_SHIFT 10u
#define TRUST_MAX_BYTES 0x2000000u
#define TRUST_MARK_WORDS ((TRUST_MAX_BYTES >> TRUST_UNIT_SHIFT) / 32u)
/* Words compared on each trusted hit: one ARM11 cache line of each copy. */
#define TRUST_PROBE_WORDS 8u
#define TRUST_MAX_LOGS 8u

void NitroPort_Log(const char *fmt, ...);

static uint32_t s_marks[TRUST_MARK_WORDS];
static uintptr_t s_base;
static uint32_t s_size;
static uint32_t s_epoch = 1; /* never 0: 0 in an entry means not trusted */
static const uint32_t *s_resource;
static uint32_t s_resource_count;
static uint32_t s_failures;

static void new_epoch(void) {
    memset(s_marks, 0, sizeof(s_marks));
    if (++s_epoch == 0) {
        s_epoch = 1;
    }
}

void kj_g3_dl_trust_init(const void *memory, size_t size_bytes) {
    s_base = (uintptr_t)memory;
    s_size = size_bytes <= TRUST_MAX_BYTES ? (uint32_t)size_bytes : 0;
    new_epoch();
}

uint32_t kj_g3_dl_trust_failures(void) {
    return s_failures;
}

/* The bits of mark word `word` that units first..last cover. */
static uint32_t mark_mask(uint32_t word, uint32_t first, uint32_t last) {
    uint32_t mask = UINT32_MAX;
    if (word == first / 32u) {
        mask &= UINT32_MAX << (first % 32u);
    }
    if (word == last / 32u) {
        mask &= UINT32_MAX >> (31u - last % 32u);
    }
    return mask;
}

void NitroPort_GxMemoryWritten(const void *dest, uint32_t size_bytes) {
    uintptr_t offset = (uintptr_t)dest - s_base;
    if (size_bytes == 0 || s_size == 0) {
        return;
    }
    if (offset >= s_size) {
        /* Outside, unless the range starts below the memory and reaches it. */
        const uintptr_t below = s_base - (uintptr_t)dest;
        if ((uintptr_t)dest >= s_base || size_bytes <= below) {
            return;
        }
        size_bytes -= (uint32_t)below;
        offset = 0;
    }
    if (size_bytes > s_size - offset) {
        size_bytes = s_size - (uint32_t)offset;
    }
    const uint32_t first = (uint32_t)offset >> TRUST_UNIT_SHIFT;
    const uint32_t last = ((uint32_t)offset + size_bytes - 1u) >> TRUST_UNIT_SHIFT;
    for (uint32_t word = first / 32u; word <= last / 32u; ++word) {
        if (s_marks[word] & mark_mask(word, first, last)) {
            new_epoch();
            return;
        }
    }
}

void NitroPort_GxResourceList(const void *list, uint32_t size_bytes) {
    s_resource = list;
    s_resource_count = size_bytes / 4u;
}

/* Mark the list's units; false when it is not wholly in watched memory. */
static bool mark_list(const uint32_t *words, uint32_t count) {
    const uintptr_t offset = (uintptr_t)words - s_base;
    if (count == 0 || offset >= s_size || count > (s_size - offset) / 4u) {
        return false;
    }
    const uint32_t first = (uint32_t)offset >> TRUST_UNIT_SHIFT;
    const uint32_t last = ((uint32_t)offset + count * 4u - 1u) >> TRUST_UNIT_SHIFT;
    for (uint32_t word = first / 32u; word <= last / 32u; ++word) {
        s_marks[word] |= mark_mask(word, first, last);
    }
    return true;
}

/* Compare one more line of a trusted list, moving through it over
 * successive pictures. */
static bool probe_matches(dl_entry *e, const uint32_t *words, uint32_t count) {
    uint32_t at = e->trust_probe;
    if (at >= count) {
        at = 0;
    }
    const uint32_t n = count - at < TRUST_PROBE_WORDS ? count - at : TRUST_PROBE_WORDS;
    e->trust_probe = at + n;
    return kj_bytes_same(e->words + at, words + at, n * 4u);
}

bool kj_g3_dl_content_same(dl_entry *e, const uint32_t *words, uint32_t count) {
    if (e->trust_epoch == s_epoch) {
        bool same = probe_matches(e, words, count);
#ifdef KJ_DL_VERIFY
        same = same && kj_bytes_same(e->words, words, count * 4u);
#endif
        if (same) {
            return true;
        }
        if (s_failures++ < TRUST_MAX_LOGS) {
            NitroPort_Log("[dltrust] MISMATCH list %08lx words %u: unreported write",
                          (unsigned long)(uintptr_t)words, (unsigned)count);
        }
        new_epoch();
        e->trust_epoch = 0;
        return false;
    }
    e->trust_epoch = 0;
    /* Mark before comparing: a write between the two then moves the epoch
     * past the one granted below. */
    const uint32_t epoch = s_epoch;
    const bool watched =
        words == s_resource && count == s_resource_count && mark_list(words, count);
    if (!kj_bytes_same(e->words, words, count * 4u)) {
        return false;
    }
    if (watched) {
        e->trust_epoch = epoch;
    }
    return true;
}
