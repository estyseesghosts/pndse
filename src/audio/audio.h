#ifndef KJ_AUDIO_AUDIO_H
#define KJ_AUDIO_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

/* Start NDSP output fed by the DS sound chip model (compat port_snd.c). If
 * NDSP cannot start, a silent thread clocks the sound chip instead; returns
 * false in that case, but the game can still wait on sound safely. */
bool kj_audio_init(void);
/* Per-V-blank bookkeeping on the game thread (cheap). Only clocks the sound
 * chip here when neither the audio thread nor the silent thread is running. */
void kj_audio_service(void);
void kj_audio_exit(void);
/* Suspend/resume seam for the applet lifecycle hook (P1). Park stops the
 * audio worker and the silent clock thread from consuming audio or
 * advancing the DS sound clock, and waits until neither is rendering;
 * resume restarts them from the pre-park position with sequencer state
 * intact. Both are idempotent and called on the game thread. */
void kj_audio_park(void);
void kj_audio_resume(void);
/* Cumulative ARM11 PMU totals of the mixer windows (prof builds; zeros
 * when unavailable). perf.c subtracts the window delta from its own. */
void kj_audio_pmu_totals(uint64_t *cycles, uint64_t *icache, uint64_t *dcache);

#endif
