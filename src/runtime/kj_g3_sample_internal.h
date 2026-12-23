/*
 * kj_g3_sample_internal.h: the sampled FIFO call profile.
 *
 * Part of kj_g3.c's translation unit: include it from there only. The hot
 * paths cross these parts, so they stay one unit and keep their state static.
 */
#ifndef KJ_G3_SAMPLE_INTERNAL_H
#define KJ_G3_SAMPLE_INTERNAL_H

#include "kj_g3_key_internal.h"

#ifndef HGSS_PROFILE_OFF
/* Sample one FIFO call in 64. Nested portions are timed only in sampled
 * calls; the remainder includes lookup, comparison, recording and probe
 * overhead. Wall time includes preemption. */
static u32 s_coarse_seq = 0x6d2b79f5u;
static u32 s_coarse_n, s_coarse_depth;
static u64 s_coarse_total, s_coarse_decode, s_coarse_replay, s_coarse_copy;
static u64 s_sample_copy_bytes;
static uint32_t s_sample_reject, s_sample_rechecks;

/* Bounded attribution of sampled calls, independent of the evicting DL cache.
 * Pointers identify a source allocation within this run, not a model asset ID.
 * No allocation, clock read or table lookup for unsampled calls. */
/* The profile entry type, slot count and output contract are shared with the
 * diagnostics formatter through kj_g3_diag_internal.h. The table stays here
 * because sampled FIFO calls append to it. */
static dl_profile s_dl_profile[DL_PROFILE_SLOTS];
static uint32_t s_dl_profile_overflow;
static uint64_t s_dl_profile_omitted_ticks;

static void dl_profile_add(const uint32_t *words, size_t count, uintptr_t caller, uint64_t ticks,
                           uint64_t decode, uint64_t replay, uint64_t copy) {
    /* Short/split traffic has many transient interior pointers. Group short
     * calls by length/caller so they cannot crowd model lists out of the table. */
    if (count < DL_MIN_WORDS) {
        words = NULL;
    }
    const unsigned start = (unsigned)(((uintptr_t)words >> 2) ^ count ^ (caller >> 2));
    for (unsigned i = 0; i < DL_PROFILE_SLOTS; ++i) {
        dl_profile *p = &s_dl_profile[(start + i) & (DL_PROFILE_SLOTS - 1u)];
        if (p->samples != 0 && (p->source != words || p->words != count || p->caller != caller)) {
            continue;
        }
        if (p->samples == 0) {
            p->source = words;
            p->words = count;
            p->caller = caller;
            p->first_swap = s_stats.swaps;
        }
        ++p->samples;
        p->hits += replay != 0;
        p->rejects |= s_sample_reject;
        p->rechecks += s_sample_rechecks;
        p->last_swap = s_stats.swaps;
        p->normals += s_sample_normals;
        p->shade_misses += s_sample_shade_misses;
        p->total += ticks;
        p->decode += decode;
        p->replay += replay;
        p->copy += copy;
        p->copy_bytes += s_sample_copy_bytes;
        if (ticks > p->max_ticks) {
            p->max_ticks = ticks;
        }
        return;
    }
    ++s_dl_profile_overflow;
    s_dl_profile_omitted_ticks += ticks;
}

/* Copy the top sampled calls into the snapshot without changing the table.
 * The engine resets the table separately, after every value has been copied.
 * Ties keep the lowest table index, as in the original report. */
static void dl_profile_top(dl_profile *out, uint32_t *count) {
    bool taken[DL_PROFILE_SLOTS] = {false};
    uint32_t n = 0;
    for (uint32_t rank = 0; rank < KJ_G3_DIAG_TOP; ++rank) {
        dl_profile *best = NULL;
        uint32_t best_i = 0;
        for (uint32_t i = 0; i < DL_PROFILE_SLOTS; ++i) {
            dl_profile *p = &s_dl_profile[i];
            if (!taken[i] && p->samples != 0 && (best == NULL || p->total > best->total)) {
                best = p;
                best_i = i;
            }
        }
        if (best == NULL) {
            break;
        }
        out[n++] = *best;
        taken[best_i] = true;
    }
    *count = n;
}
#endif

#endif
