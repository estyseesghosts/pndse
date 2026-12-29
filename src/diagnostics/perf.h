#ifndef KJ_DIAGNOSTICS_PERF_H
#define KJ_DIAGNOSTICS_PERF_H

#include <stdbool.h>
#include <stdint.h>

/* Per-frame stage timing in ARM11 ticks. PUBLISH is the parent of G2D, G3D,
 * GPU_WAIT and SUBMIT: never add it to them. CAPTURE is a subset of LOGIC
 * (G3 FIFO capture/decode while a scene is being produced, measured in
 * NitroPort_GxFifoWords): never add it to LOGIC either. The PUB_* stages
 * are report-only subsets of PUBLISH (hot-path Defect 8) and the VB_*
 * stages subsets of LOGIC/VBLANK_WAIT (Defect 9): never added into their
 * parents either, and [gamecpu] active sums are unchanged. PUB_SWAP is the
 * bounded wait for the previous swap (renderer_wait_shown), kept out of
 * PUB_PREPARE so a display wait is not read as prepare work. New stages
 * append before KJ_PERF_STAGE_COUNT only (perf_test indexes by name).
 * G2D is reported exclusive of G3D (the 3D draw is nested in the screen
 * draw). LOGIC excludes V-blank waits. */
enum kj_perf_stage {
    KJ_PERF_LOGIC,
    KJ_PERF_CAPTURE,
    KJ_PERF_VBLANK_WAIT,
    KJ_PERF_G2D,
    KJ_PERF_G3D,
    KJ_PERF_GPU_WAIT,
    KJ_PERF_SUBMIT,
    KJ_PERF_PUBLISH,
    KJ_PERF_PUB_PREPARE,
    KJ_PERF_PUB_DRAW,
    KJ_PERF_PUB_RECORD,
    KJ_PERF_VB_SERVICES,
    KJ_PERF_VB_UPDATE,
    KJ_PERF_2D_PREP,
    KJ_PERF_AFFINE,
    KJ_PERF_PUB_SWAP,
    KJ_PERF_STAGE_COUNT
};

/* Per-frame event counts, reported with each logged hitch. */
enum kj_perf_count {
    KJ_COUNT_TILE_CONV,  /* atlas tile conversions */
    KJ_COUNT_SPANS,      /* 2D spans drawn */
    KJ_COUNT_QUADS,      /* 2D quads built */
    KJ_COUNT_TEX_UPLOAD, /* 3D texture conversions */
    KJ_COUNT_TEX_BYTES,  /* 3D texture bytes compared */
    KJ_COUNT_COUNT
};
/* 32-bit hardware counters wrap at 2^32 (16.0 s of cycles at 268 MHz).
 * A span read at most one frame apart is far below one wrap, so the low
 * 32 bits of the difference ARE the elapsed count (plain unsigned
 * subtraction handles the wrap exactly). Longer intervals cannot be
 * reconstructed from a truncated pair -- do not try; sample more often. */

#ifndef HGSS_PROFILE_OFF
extern uint32_t kj_perf_counts[KJ_COUNT_COUNT];
#define kj_perf_count(c, n) (kj_perf_counts[(c)] += (uint32_t)(n))

void kj_perf_vblank_begin(void);
void kj_perf_vblank_end(void);
/* Scene serial is the DS SWAP_BUFFERS identity, not proof of a changed pose. */
void kj_perf_publish_begin(uint32_t scene_serial);
/* game_frame: the published game frame (for locating hitches); call after
 * the frame is submitted. */
void kj_perf_publish_end(uint32_t game_frame);
/* A skipped picture: records its game CPU sample without a submission. */
void kj_perf_present_skipped(uint32_t game_frame);
/* An empty submission (no targets drawn, so the previous picture stays on
 * screen): records its game CPU sample but does NOT clear presentation
 * deadlines or count as a presented picture. */
void kj_perf_publish_empty(uint32_t game_frame);
uint64_t kj_perf_now(void);
void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks);
/* CAPTURE timing gate (hot-path Defect 3): true on a PRNG-strided 1/16
 * of game frames, stable within a frame; the stride advances in
 * record_game_logic, which both the publish and present-skipped paths
 * share, so skipped pictures advance it exactly like published ones.
 * KJ_MEASURE builds skip the sampled capture timing entirely. */
bool kj_perf_capture_sampled(void);
/* Boot-time PMU validation (prof builds, 3DS only): runs known-size
 * straight-line loops and logs cycles and I-cache misses per call. If the
 * 32 KiB loop does not miss an order of magnitude more per call than the
 * 4 KiB one, the counters are not measuring what the session assumes and
 * every PMU number in the run should be distrusted. */
void kj_perf_pmu_selftest(void);

#else
#define kj_perf_count(c, n) ((void)0)
#define kj_perf_vblank_begin() ((void)0)
#define kj_perf_vblank_end() ((void)0)
#define kj_perf_publish_begin(scene_serial) ((void)0)
#define kj_perf_publish_end(frame) ((void)0)
#define kj_perf_present_skipped(frame) ((void)0)
#define kj_perf_publish_empty(frame) ((void)0)
#define kj_perf_now() (0ull)
#define kj_perf_add(stage, ticks) ((void)0)
#define kj_perf_capture_sampled() (false)
#define kj_perf_pmu_selftest() ((void)0)
#endif

/* Host filesystem attribution counters and host-read flag (profile builds).
 * Engine-side and self-contained: a port's pack reader reports each blocking
 * host read with NitroPort_FsRecordRead (or sets the host-read flag around the
 * fseek+fread), and perf.c logs the window delta as [fsstat]. Owned by the
 * game thread only, so no synchronisation is needed. The latch exists because
 * a stall sample is taken after pack_read_at has returned, when the
 * instantaneous flag is already clear. */
typedef struct NitroPortFsStats {
    uint32_t reads;
    uint64_t bytes;
    uint64_t host_nanos;
    uint32_t cache_misses;
    uint64_t readahead_bytes;
    uint64_t max_read_nanos;
} NitroPortFsStats;

void NitroPort_FsStatsSnapshot(NitroPortFsStats *out);
void NitroPort_FsStatsReset(void);
void NitroPort_FsRecordRead(uint32_t bytes, uint64_t host_nanos, bool cache_miss,
                            uint64_t readahead_bytes);
void NitroPort_SetHostRead(bool in_read);
bool NitroPort_InHostRead(void);
bool NitroPort_TakeHostRead(void);
/* A port with a pack cache of its own may define this to log about it after
 * each window's [fsstat]. */
__attribute__((weak)) void NitroPort_FsReport(void);

#endif
