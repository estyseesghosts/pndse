/*
 * kj_g3_dl_trust.h: decide whether a retained display list still matches the
 * game's copy without reading both copies every picture. Private to
 * engine/src/runtime.
 *
 * A list is trusted when three things hold: it lives inside a loaded model
 * (the game's libraries only read those, see NitroPort_GxResourceList), it
 * once compared equal in full, and no reported write, free or load has
 * touched its memory since. Every other list is compared in full.
 */
#ifndef KJ_G3_DL_TRUST_H
#define KJ_G3_DL_TRUST_H

#include "kj_g3_dl_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The memory (at most 32 MiB) whose writes are reported through
 * NitroPort_GxMemoryWritten. Until this is called nothing is trusted. Only
 * the address is used; the memory is never read through it. */
void kj_g3_dl_trust_init(const void *memory, size_t size_bytes);

/* True when `words` still holds the `count` words retained in e->words. The
 * caller must replace e->words and drop the recording when it is false. */
bool kj_g3_dl_content_same(dl_entry *e, const uint32_t *words, uint32_t count);

/* Trusted lists found changed by the spot check: a writer that does not
 * report itself. Expected to stay zero. */
uint32_t kj_g3_dl_trust_failures(void);

#endif
