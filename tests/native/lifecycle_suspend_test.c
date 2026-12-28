/*
 * lifecycle_suspend_test.c: host harness for APT suspend, sleep and HOME cycles.
 *
 * Compiled with the real app/main.c (as app_main), app/input.c,
 * runtime/kj_frame.c, compat/nitro/src/port_timer.c and
 * runtime/kj_capture_rules.c against libctru/NitroSDK test doubles. The harness
 * drives main() -> aptHook -> aptMainLoop -> kj_ctr_vblank ->
 * NitroPort_OnFrame, with a controllable wall clock that jumps while the
 * process is suspended.
 */

#include "app/app.h"
#include "app/config.h"
#include "app/input.h"
#include "diagnostics/perf.h"
#include "runtime/kj_bridge.h"
#include "runtime/kj_g3_diag_internal.h"
#include "runtime/kj_port.h"
#include "storage/paths.h"

#include <nitro.h>
#include <nitro_port.h>
#include <3ds.h>
#include <citro3d.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

/* The defining translation units compile these under p1_* names so the
 * harness can note each call in order. Weak so the same harness reproduces
 * the missing behaviour against the parent commit. */
void p1_kj_input_clear(void) __attribute__((weak));
void p1_kj_ds_force_publish(void) __attribute__((weak));
void p1_NitroPort_TimerClockRestore(void) __attribute__((weak));

/* Declared by NitroSDK's patched timer header on target. */
void NitroPort_TimerSetReload(int id, u16 count);
void NitroPort_TimerSetControl(int id, u16 control);
#define TMCNT_ENABLE 0x0080

/* main.c is compiled as app_main so this harness owns main(). */
int app_main(int argc, char **argv);

static int s_failures;
static bool s_in_hook;

#define CHECK(cond, ...)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            ++s_failures;                                                                          \
            printf("FAIL ");                                                                       \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                         \
        }                                                                                          \
    } while (0)

/* ------------------------------------------------------------ fake clocks */

static uint64_t g_now_ns;
static uint32_t g_frame_counter;

uint64_t NitroPortPlatform_Nanoseconds(void) {
    return g_now_ns;
}

uint32_t C3D_FrameCounter(int screen) {
    (void)screen;
    return g_frame_counter;
}

uint64_t svcGetSystemTick(void) {
    return g_now_ns * 268111856ULL / 1000000000ULL;
}

Result svcGetSystemInfo(s64 *out, int type, int param) {
    (void)type;
    (void)param;
    *out = 0;
    return -1;
}

/* -------------------------------------------------------------- APT hooks */

#define MAX_HOOKS 16
static APT_HookFn s_hook_fn;
static void *s_hook_param;
static int s_hook_registrations;
static bool s_home_allowed;
static APT_HookType s_next_hooks[MAX_HOOKS];
static unsigned s_next_hook_count;
static unsigned s_next_hook_pos;
static uint64_t s_suspend_gap_ns;
static bool s_close_requested;

void aptHook(aptHookCookie *cookie, APT_HookFn fn, void *param) {
    (void)cookie;
    ++s_hook_registrations;
    s_hook_fn = fn;
    s_hook_param = param;
}

void aptSetHomeAllowed(bool allowed) {
    s_home_allowed = allowed;
}

Result APT_CheckNew3DS(bool *is_new) {
    *is_new = false;
    return 0;
}

Result APT_GetProgramID(u64 *out) {
    *out = 0x0004000000000000ULL;
    return 0;
}

void aptSetChainloaderToSelf(void) {
}

void gfxSetScreenFormat(int screen, int fmt) {
    (void)screen;
    (void)fmt;
}

void gfxSetDoubleBuffering(int screen, bool dbl) {
    (void)screen;
    (void)dbl;
}

static void fire_hook(APT_HookType hook) {
    if (s_hook_fn == NULL) {
        return;
    }
    s_in_hook = true;
    s_hook_fn(hook, s_hook_param);
    s_in_hook = false;
}

bool aptMainLoop(void) {
    /* libctru fires ONSUSPEND, blocks through HOME/sleep, then ONRESTORE
     * before aptMainLoop returns. */
    while (s_next_hook_pos < s_next_hook_count) {
        APT_HookType hook = s_next_hooks[s_next_hook_pos++];
        fire_hook(hook);
        if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) {
            g_now_ns += s_suspend_gap_ns;
        }
    }
    return !s_close_requested;
}

static void queue_hooks(uint64_t gap_ns, unsigned count, ...) {
    va_list args;

    s_next_hook_count = count;
    s_next_hook_pos = 0;
    s_suspend_gap_ns = gap_ns;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i) {
        s_next_hooks[i] = (APT_HookType)va_arg(args, int);
    }
    va_end(args);
}

/* ---------------------------------------------- libctru / citro3d doubles */

static uint32_t g_hid_keys;
static touchPosition g_touch_pos;

void osSetSpeedupEnable(bool enable) {
    (void)enable;
}

void hidScanInput(void) {
}

uint32_t hidKeysHeld(void) {
    return g_hid_keys;
}

uint32_t hidKeysDown(void) {
    return 0;
}

void hidTouchRead(touchPosition *pos) {
    *pos = g_touch_pos;
}

void gfxInitDefault(void) {
}

void gfxSet3D(bool enable) {
    (void)enable;
}

void gfxExit(void) {
}

void gfxFlushBuffers(void) {
}

void gfxSwapBuffers(void) {
}

void consoleInit(int screen, void *ctx) {
    (void)screen;
    (void)ctx;
}

void romfsExit(void) {
}

static ThreadFunc s_gsp_cb;
static void *s_gsp_cb_arg;
static bool g_signal_vblank;
static int g_wait_timeout_calls;
static int g_unbounded_wait_calls;

void gspSetEventCallback(GSPGPU_Event id, ThreadFunc cb, void *data, bool oneShot) {
    if (id == GSPGPU_EVENT_VBlank0) {
        s_gsp_cb = cb;
        s_gsp_cb_arg = data;
    }
    (void)oneShot;
}

void gspWaitForVBlank(void) {
    ++g_unbounded_wait_calls;
    if (g_unbounded_wait_calls > 4) {
        printf("FAIL pacing loop called unbounded gspWaitForVBlank repeatedly\n");
        exit(1);
    }
}

void LightEvent_Init(LightEvent *event, ResetType reset_type) {
    (void)reset_type;
    memset(event, 0, sizeof(*event));
}

void LightEvent_Signal(LightEvent *event) {
    (void)event;
}

int LightEvent_WaitTimeout(LightEvent *event, int64_t timeout_ns) {
    (void)event;
    (void)timeout_ns;
    ++g_wait_timeout_calls;
    if (s_gsp_cb != NULL) {
        s_gsp_cb(s_gsp_cb_arg);
    }
    return g_signal_vblank ? 0 : -1;
}

/* --------------------------------------------------------- event loggers */

#define EVENTS_MAX 256
static const char *s_events[EVENTS_MAX];
static unsigned s_events_count;

static void note(const char *event) {
    if (s_events_count < EVENTS_MAX) {
        s_events[s_events_count++] = event;
    }
    if (s_in_hook) {
        ++s_failures;
        printf("FAIL heavy work inside aptHook: %s\n", event);
    }
}

static void require_order(const char *first, const char *second) {
    int a = -1, b = -1;

    for (unsigned i = 0; i < s_events_count; ++i) {
        if (strcmp(s_events[i], first) == 0 && a < 0) {
            a = (int)i;
        }
        if (strcmp(s_events[i], second) == 0 && b < 0) {
            b = (int)i;
        }
    }
    CHECK(a >= 0 && b > a, "expected %s then %s (got %d, %d)", first, second, a, b);
}

static int s_card_flushes;
static int s_park_calls;
static int s_resume_calls;
static int s_input_clears;
static int s_publish_calls;
static int s_force_publish_calls;
static int s_timer_restores;
static int s_armed_true_calls;
static bool s_skip_next_picture;

void NitroPort_CardFlush(void) {
    note("card_flush");
    ++s_card_flushes;
}

void kj_audio_park(void) {
    note("audio_park");
    ++s_park_calls;
}

void kj_audio_resume(void) {
    note("audio_resume");
    ++s_resume_calls;
}

void kj_input_clear(void) {
    note("input_clear");
    ++s_input_clears;
    if (p1_kj_input_clear != NULL) {
        p1_kj_input_clear();
    }
}

void kj_ds_force_publish(void) {
    note("force_publish");
    ++s_force_publish_calls;
    if (p1_kj_ds_force_publish != NULL) {
        p1_kj_ds_force_publish();
    }
}

void NitroPort_TimerClockRestore(void) {
    note("timer_restore");
    ++s_timer_restores;
    if (p1_NitroPort_TimerClockRestore != NULL) {
        p1_NitroPort_TimerClockRestore();
    }
}

/* --------------------------------------------------------- app doubles */

static kj_paths g_paths;

const kj_paths *kj_paths_init(void) {
    strcpy(g_paths.root, "sdmc:/3ds/test");
    strcpy(g_paths.pack_file, "sdmc:/3ds/test/pack.bin");
    strcpy(g_paths.manifest_file, "sdmc:/3ds/test/manifest.txt");
    strcpy(g_paths.save_file, "sdmc:/3ds/test/save.sav");
    strcpy(g_paths.log_file, "sdmc:/3ds/test/logs/log.txt");
    return &g_paths;
}

const kj_port_desc kj_port = {
    .name = "lifecycle-test",
    .sd_root = "sdmc:/3ds/test",
    .forwarder_prefix = "test-forwarder:restore=",
    .edition = "heartgold",
    .pack_build_id = "test",
    .rom_title = "TEST",
    .rom_game_code = "TST",
    .mac_address = {1, 2, 3, 4, 5, 6},
};

const char *kj_ds_edition_name(void) {
    return "heartgold";
}

void kj_log_init(const char *path) {
    (void)path;
}

void kj_log_shutdown(void) {
}

void kj_log_flush_now(void) {
    note("log_flush_now");
}

void kj_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kj_log(const char *fmt, ...) {
    (void)fmt;
}

void kj_crash_init(const char *path) {
    (void)path;
}

void kj_crash_install(void) {
}

void kj_script_load(const char *path) {
    (void)path;
}

uint32_t kj_script_end(void) {
    return 0;
}

bool kj_script_input(uint32_t vblank, uint16_t *keys, bool *touch, uint16_t *tx, uint16_t *ty) {
    (void)vblank;
    (void)keys;
    (void)touch;
    (void)tx;
    (void)ty;
    return false;
}

void kj_layout_override_load(const char *path) {
    (void)path;
}

kj_config_status kj_config_load(const char *path, kj_field_scale *want,
                                kj_field_scale *effective) {
    (void)path;
    *want = KJ_FIELD_SCALE_LEGACY;
    *effective = KJ_FIELD_SCALE_LEGACY;
    return KJ_CONFIG_MISSING;
}

void kj_cheats_load(const char *folder, const char *game, uint32_t seed) {
    (void)folder;
    (void)game;
    (void)seed;
}

const char *kj_ds_open_pack(const char *pak, const char *manifest) {
    (void)pak;
    (void)manifest;
    return NULL;
}

bool kj_renderer_init(void) {
    return true;
}

void kj_renderer_exit(void) {
}

bool kj_save_backend_init(const kj_paths *paths) {
    (void)paths;
    return true;
}

uint16_t kj_speed_buttons(uint16_t keys) {
    return keys;
}

unsigned kj_speed_now(void) {
    return 1;
}

bool kj_speed_waits(void) {
    return true;
}

bool kj_audio_init(void) {
    return true;
}

void kj_audio_service(void) {
}

void kj_audio_exit(void) {
}

void kj_perf_vblank_begin(void) {
}

void kj_perf_vblank_end(void) {
}

void kj_perf_publish_begin(uint32_t serial) {
    (void)serial;
}

void kj_perf_publish_end(uint32_t frame) {
    (void)frame;
}

void kj_perf_present_skipped(uint32_t frame) {
    (void)frame;
}

uint64_t kj_perf_now(void) {
    return 0;
}

void kj_perf_add(enum kj_perf_stage stage, uint64_t ticks) {
    (void)stage;
    (void)ticks;
}

void kj_perf_pmu_selftest(void) {
}

void kj_ctr_publish_frame(const kj_frame_input *in) {
    (void)in;
    note("publish");
    ++s_publish_calls;
}

bool kj_ctr_capture_next_frame(bool capture_armed) {
    note("capture_next_frame");
    if (capture_armed) {
        ++s_armed_true_calls;
        s_skip_next_picture = false;
    }
    /* Simulate a renderer that would otherwise dry-skip the next picture
     * after resume (30 Hz cadence / behind). */
    return !s_skip_next_picture;
}

/* ------------------------------------------------------- DS side doubles */

uint8_t NitroPort_IoReg[HW_IOREG_SIZE] __attribute__((aligned(32)));
uint8_t NitroPort_Pltt[0x800] __attribute__((aligned(32)));
uint8_t NitroPort_Oam[0x800] __attribute__((aligned(32)));
uint8_t NitroPort_LcdcVram[0xA4000] __attribute__((aligned(32)));

volatile uint32_t reg_OS_IE;
volatile uint32_t reg_OS_IF;
volatile uint16_t reg_GX_VCOUNT;

NitroLineRegs NitroPort_LineRegs;

void NitroPort_Log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

void NitroPort_SoundPumpReplies(void) {
}

BOOL NitroPort_HBlankLinesOnce(void) {
    return FALSE;
}

const int8_t *NitroPort_WideObjOffsets(void) {
    return NULL;
}

const unsigned char *NitroPort_VramBgView(int engine) {
    (void)engine;
    return NitroPort_LcdcVram;
}

const unsigned char *NitroPort_VramObjView(int engine) {
    (void)engine;
    return NitroPort_LcdcVram;
}

void NitroPort_SetButtons(u16 held, BOOL lidClosed) {
    (void)held;
    (void)lidClosed;
}

void NitroPort_SetTouch(BOOL down, u16 x, u16 y) {
    (void)down;
    (void)x;
    (void)y;
}

uint32_t kj_g3_player_rgb(void) {
    return 0;
}

const kj_g3_frame *kj_g3_take_frame(void) {
    return NULL;
}

void kj_g3_set_capture(bool capture) {
    (void)capture;
}

void kj_g3_log_op_profile(void) {
}

void kj_g3_take_profile(uint32_t *fifo_calls, uint32_t *fifo_words, uint32_t *direct_words,
                        uint32_t *commands) {
    *fifo_calls = *fifo_words = *direct_words = *commands = 0;
}

void kj_screen_snapshot(kj_screen_state *out) {
    memset(out, 0, sizeof(*out));
}

void kj_field_view_set_scene(uint32_t screen_id, uint32_t generation) {
    (void)screen_id;
    (void)generation;
}

void kj_g3_diag_note_window(uint32_t game_frames, uint32_t pictures) {
    (void)game_frames;
    (void)pictures;
}

void kj_g3_diag_capture(kj_g3_diag *out) {
    memset(out, 0, sizeof(*out));
}

void kj_g3_diag_reset(void) {
}

void kj_g3_diag_log(const kj_g3_diag *snap) {
    (void)snap;
}

/* -------------------------------------------------------------- scenario */

static void tick(void) {
    ++g_frame_counter;
    CHECK(kj_ctr_vblank(), "kj_ctr_vblank returned false on a normal tick");
    NitroPort_OnFrame();
}

static void expect_lifecycle(const char *label, int flushes, int restores,
                             int parks, int resumes, int clears, int force, int publishes,
                             int armed) {
    CHECK(s_card_flushes == flushes, "%s: card flushes %d (expected %d)", label, s_card_flushes,
          flushes);
    CHECK(s_timer_restores == restores, "%s: timer restores %d (expected %d)", label,
          s_timer_restores, restores);
    CHECK(s_park_calls == parks, "%s: audio parks %d (expected %d)", label, s_park_calls, parks);
    CHECK(s_resume_calls == resumes, "%s: audio resumes %d (expected %d)", label, s_resume_calls,
          resumes);
    CHECK(s_input_clears == clears, "%s: input clears %d (expected %d)", label, s_input_clears,
          clears);
    CHECK(s_force_publish_calls == force, "%s: force publishes %d (expected %d)", label,
          s_force_publish_calls, force);
    CHECK(s_publish_calls == publishes, "%s: publishes %d (expected %d)", label, s_publish_calls,
          publishes);
    CHECK(s_armed_true_calls == armed, "%s: armed publishes %d (expected %d)", label,
          s_armed_true_calls, armed);
}

/* Runs inside the real main() as the "game": drives suspend cycles on the
 * real hook, timer, input and frame bridge. */
void kj_game_main(const kj_game_settings *settings) {
    (void)settings;

    CHECK(s_hook_registrations == 1, "aptHook registrations %d (expected 1)", s_hook_registrations);
    CHECK(s_home_allowed, "aptSetHomeAllowed(true) was not called at boot");
    CHECK(p1_kj_input_clear != NULL, "input.c has no kj_input_clear implementation");
    CHECK(p1_kj_ds_force_publish != NULL, "kj_frame.c has no kj_ds_force_publish implementation");
    CHECK(p1_NitroPort_TimerClockRestore != NULL,
          "port_timer.c has no clock restore implementation");

    /* Run a normal tick and sample held input. */
    g_now_ns = 1000000000ULL;
    NitroPort_TimerSetReload(0, 0);
    NitroPort_TimerSetControl(0, TMCNT_ENABLE);
    g_now_ns += 100000000ULL;
    NitroPort_SyncTimers();
    const u64 before_cycles = NitroPort_Cycles();
    const u16 before_vcount = reg_GX_VCOUNT;
    CHECK(before_cycles > 0, "DS clock did not advance before suspend");

    g_hid_keys = KEY_A | KEY_TOUCH;
    g_touch_pos.px = 100;
    g_touch_pos.py = 50;
    tick();
    NitroPort_VBlankWorkDone();
    CHECK(kj_ctr_input()->keys == 0x0001, "input sample lost KEY_A (got 0x%04x)",
          (unsigned)kj_ctr_input()->keys);
    CHECK(kj_ctr_input()->touch, "input sample lost touch");
    CHECK(s_publish_calls == 1, "normal publish missing");

    /* Directly verify input clearing while a button and touch are held. */
    kj_input_clear();
    CHECK(kj_ctr_input()->keys == 0 && !kj_ctr_input()->touch && kj_ctr_input()->touch_x == 0 &&
              kj_ctr_input()->touch_y == 0,
          "kj_input_clear left stale input behind");

    g_hid_keys = 0;
    s_skip_next_picture = true; /* the renderer would dry-skip the next picture */
    s_events_count = 0;
    const int home_flushes = s_card_flushes;
    const int home_restores = s_timer_restores;
    const int home_parks = s_park_calls;
    const int home_resumes = s_resume_calls;
    const int home_clears = s_input_clears;
    const int home_force = s_force_publish_calls;
    const int home_publishes = s_publish_calls;
    const int home_armed = s_armed_true_calls;

    /* HOME cycle: ONSUSPEND, 60 s in the HOME menu, ONRESTORE. */
    queue_hooks(60000000000ULL, 2, APTHOOK_ONSUSPEND, APTHOOK_ONRESTORE);
    tick();
    CHECK(NitroPort_Cycles() == before_cycles, "timer clock jumped across HOME (%llu -> %llu)",
          (unsigned long long)before_cycles, (unsigned long long)NitroPort_Cycles());
    NitroPort_SyncTimers();
    CHECK(NitroPort_Cycles() == before_cycles, "timer sync advanced clock after HOME restore");
    CHECK(reg_GX_VCOUNT == before_vcount, "V-count phase changed after HOME restore");
    expect_lifecycle("HOME", home_flushes + 1, home_restores + 1, home_parks + 1,
                     home_resumes + 1, home_clears + 1, home_force + 1, home_publishes + 1,
                     home_armed + 1);
    CHECK(kj_ctr_input()->keys == 0 && !kj_ctr_input()->touch,
          "stale held input survived HOME restore");
    require_order("card_flush", "audio_park");
    require_order("audio_park", "timer_restore");
    require_order("timer_restore", "input_clear");
    require_order("input_clear", "audio_resume");
    require_order("audio_resume", "force_publish");
    require_order("force_publish", "publish");

    /* Lid sleep cycle: ONSLEEP, 5 s asleep, ONWAKEUP. */
    g_hid_keys = KEY_B;
    tick();
    CHECK(kj_ctr_input()->keys == 0x0002, "input sample lost KEY_B");
    g_hid_keys = 0;
    s_events_count = 0;
    const u64 sleep_cycles = NitroPort_Cycles();
    queue_hooks(5000000000ULL, 2, APTHOOK_ONSLEEP, APTHOOK_ONWAKEUP);
    tick();
    CHECK(NitroPort_Cycles() == sleep_cycles, "timer clock jumped across lid sleep");
    expect_lifecycle("sleep", 2, 2, 2, 2, 3, 2, 3, 2);

    /* Bounded GSP wait: freeze the frame counter below s_emulated and make
     * every LightEvent wait time out. kj_ctr_vblank must return promptly. */
    queue_hooks(0, 0);
    g_signal_vblank = false;
    const int waits_before = g_wait_timeout_calls;
    g_frame_counter = 0;
    CHECK(kj_ctr_vblank(), "bounded GSP wait did not let the tick proceed");
    CHECK(g_wait_timeout_calls > waits_before, "bounded GSP wait did not wait");
    CHECK(g_unbounded_wait_calls == 0, "pacing loop called unbounded gspWaitForVBlank");

    /* ONEXIT must only set a flag: no SD or other I/O in the hook. */
    s_events_count = 0;
    queue_hooks(0, 1, APTHOOK_ONEXIT);
    fire_hook(APTHOOK_ONEXIT);
    CHECK(s_events_count == 0, "ONEXIT hook did work");
    CHECK(s_card_flushes == 2, "ONEXIT hook flushed the card");
}

int main(void) {
    /* port_timer.c addresses timer registers through a u32; map a low page
     * so the host build can exercise the real register writes. */
    void *regs = mmap((void *)0x04000000u, 4096, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (regs == MAP_FAILED) {
        printf("FAIL could not map low timer registers\n");
        return 1;
    }
    memset(regs, 0, 64);
    app_main(0, NULL);
    if (s_failures != 0) {
        printf("lifecycle suspend: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("lifecycle suspend: PASS\n");
    return 0;
}
