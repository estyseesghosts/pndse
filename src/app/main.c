/*
 * main.c: the program's 3DS entry, lifecycle and the 3DS side of the frame bridge.
 *
 * The original game runs on this (main) thread: kj_game_main never returns.
 * Every emulated DS V-blank comes back here through kj_ctr_vblank (pacing,
 * input, APT); once per game frame kj_ctr_publish_frame hands the coherent DS
 * state to the renderer. There is exactly one frame loop: the game's.
 *
 * O3DS baseline: the program never enables the New 3DS
 * clock/L2 and runs in the ordinary 64 MB application memory mode.
 */

#include "app/app.h"
#include "app/cheats.h"
#include "app/config.h"
#include "app/input.h"
#include "app/script.h"
#include "app/speed.h"
#include "audio/audio.h"
#include "diagnostics/crash.h"
#include "diagnostics/log.h"
#include "diagnostics/perf.h"
#include "graphics/layout/override.h"
#include "graphics/renderer.h"
#include "runtime/kj_bridge.h"
#include "runtime/kj_port.h"
#include "storage/paths.h"

#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Cross-boundary seams declared here so this side never pulls NitroSDK
 * headers (kj_bridge.h keeps the ABI boundary clean). The audio park/resume
 * declarations come from audio/audio.h above. */
void kj_input_clear(void);
void kj_ds_force_publish(void);
void NitroPort_CardFlush(void);
void NitroPort_TimerClockRestore(void);

/* The game thread is this one; DS stacks were sized for 16 KB of DTCM but
 * GCC code needs far more (hgss-3ds found 512 KB insufficient once). */
u32 __stacksize__ = 1024 * 1024;

/* One aptHook registration for the whole app. The hook only sets flags;
 * aptMainLoop runs it on this thread (ONEXIT on aptExit), so a plain volatile
 * word is enough to carry the events back into the V-blank. */
enum {
    APT_EVENT_SUSPEND = 1u << 0,
    APT_EVENT_RESTORE = 1u << 1,
    APT_EVENT_EXIT = 1u << 2,
};
static volatile u32 s_apt_events;
static aptHookCookie s_apt_cookie;
static int s_argc;
static char **s_argv;

static void apt_lifecycle_hook(APT_HookType hook, void *param) {
    (void)param;
    switch (hook) {
    case APTHOOK_ONSUSPEND:
    case APTHOOK_ONSLEEP:
        s_apt_events |= APT_EVENT_SUSPEND;
        break;
    case APTHOOK_ONRESTORE:
    case APTHOOK_ONWAKEUP:
        s_apt_events |= APT_EVENT_RESTORE;
        break;
    case APTHOOK_ONEXIT:
        /* ONEXIT fires after fsExit(): never touch files or services here. */
        s_apt_events |= APT_EVENT_EXIT;
        break;
    default:
        break;
    }
}

/* Act on hook flags on the game thread, never in the hook. ONSUSPEND and
 * ONRESTORE can both be pending by the time aptMainLoop returns from HOME,
 * so the order here matters. */
static void handle_apt_events(void) {
    const u32 events = s_apt_events;

    if (events == 0) {
        return;
    }
    s_apt_events = 0;
    if (events & APT_EVENT_SUSPEND) {
        NitroPort_CardFlush();
        kj_audio_park();
    }
    if (events & APT_EVENT_RESTORE) {
        NitroPort_TimerClockRestore();
        kj_input_clear();
        kj_audio_resume();
        kj_ds_force_publish();
    }
}

/* gspWaitForVBlank() waits forever if a GSP V-blank event is missed. The
 * VBlank0 callback runs on libctru's existing GSP event thread (no new thread)
 * and signals a LightEvent we can wait on with a deadline. */
#define GSP_VBLANK_TIMEOUT_NS 50000000LL /* ~3 display refreshes */
#define GSP_VBLANK_MAX_WAITS 3u
static LightEvent s_vblank_event;
static u32 s_gsp_timeouts;

static void vblank_callback(void *arg) {
    (void)arg;
    LightEvent_Signal(&s_vblank_event);
}

static bool wait_one_vblank_bounded(void) {
    return LightEvent_WaitTimeout(&s_vblank_event, GSP_VBLANK_TIMEOUT_NS) == 0;
}

static bool s_closing;
static u32 s_vblank_count;

/* Pacing lock (the scheduling bridge, FRAME_PIPELINE.md): emulated DS
 * V-blank N completes at physical V-blank N counted from s_base. A frame
 * that ran long does not wait: the next DS frame starts at once and catches
 * up, so the game never loses DS time against the audio, which runs on the
 * real clock (a lost V-blank is a permanent music/picture desync). A stall
 * longer than RESYNC_VBLANKS (loads, HOME) resynchronises instead of
 * fast-forwarding. */
#define RESYNC_VBLANKS 30u
static u32 s_base;
static u32 s_emulated;
static u32 s_late_vblanks, s_resyncs;

static u32 real_vblanks(void) {
    return C3D_FrameCounter(0) - s_base;
}

u32 kj_pacing_behind(void) {
    const u32 real = real_vblanks();
    return real > s_emulated ? real - s_emulated : 0;
}

void kj_pacing_stats(u32 *late, u32 *resyncs) {
    *late = s_late_vblanks;
    *resyncs = s_resyncs;
    s_late_vblanks = s_resyncs = 0;
}

static void fatal_screen(const char *title, const char *detail) {
    /* No game is running: a text console on the bottom screen is fine. */
    gfxInitDefault();
    consoleInit(GFX_BOTTOM, NULL);
    printf("\x1b[1;1H%s\n\n%s\n\n%s\n\nPress START to exit.\n", kj_port.name, title,
           detail != NULL ? detail : "");
    kj_log("[fatal] %s: %s", title, detail != NULL ? detail : "");
    kj_log_flush_now();
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) {
            break;
        }
        gfxFlushBuffers();
        gfxSwapBuffers();
        (void)wait_one_vblank_bounded();
    }
    gfxExit();
    exit(1);
}

/* Non-fatal bottom-screen console line in fatal_screen's pattern. The
 * renderer's first picture draws over it; consoleInit switches the bottom
 * screen to RGB565 and single buffering, so restore the gfxInitDefault
 * settings before any C3D work starts. */
static void console_notice(const char *text) {
    consoleInit(GFX_BOTTOM, NULL);
    printf("\x1b[1;1H%s\n\n%s\n", kj_port.name, text);
    gfxFlushBuffers();
    gfxSwapBuffers();
    (void)wait_one_vblank_bounded();
    gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
    gfxSetDoubleBuffering(GFX_BOTTOM, true);
}

/* K4 seam map: the pack is a slow SD read, so present a minimal loading
 * frame between gfxInitDefault() and kj_ds_open_pack(). */
static void loading_screen(void) {
    console_notice("Loading...");
}

/* Every game thread installs the crash handler (compat platform hook). */
void NitroPort_PlatformThreadStarted(void) {
    kj_crash_install();
}

bool kj_ctr_vblank(void) {
    kj_perf_vblank_begin();
#ifndef HGSS_PROFILE_OFF
    /* Services sub-stage (hot-path Defect 9): apt/input/audio-service
     * segment, a subset of VBLANK_WAIT. The end read sits at the
     * kj_audio_service joint below; the resync spin re-reads
     * real_vblanks() every iteration, so one tick read at the joint
     * cannot stale its deadline. No calls are reordered. */
    const u64 services_start = kj_perf_now();
#endif
    /* One owner of APT, once per V-blank (hgss-3ds pitfall: "APT has one
     * owner"). aptMainLoop handles HOME, sleep and the close request. */
    if (!aptMainLoop()) {
        s_closing = true;
        return false;
    }
    handle_apt_events();
    kj_input_sample();
    if (kj_script_end() != 0 && s_vblank_count >= kj_script_end()) {
        kj_log("[script] end at V-blank %lu", (unsigned long)s_vblank_count);
        s_closing = true;
        return false;
    }
    kj_audio_service();
#ifndef HGSS_PROFILE_OFF
    kj_perf_add(KJ_PERF_VB_SERVICES, kj_perf_now() - services_start);
#endif
    /* One emulated DS V-blank per physical top-screen V-blank, locked to
     * the real V-blank count. */
    if (!kj_speed_waits()) { /* fast-forward: no screen refresh for this one */
        ++s_vblank_count;
        kj_perf_vblank_end();
        return true;
    }
    u32 real = real_vblanks();
    if (real > s_emulated + RESYNC_VBLANKS) {
        s_base += real - s_emulated - 1u;
#ifndef HGSS_PROFILE_OFF
        ++s_resyncs;
#endif
        real = real_vblanks();
    }
    if (real <= s_emulated) {
        unsigned waits = 0;
        while (real_vblanks() <= s_emulated && waits < GSP_VBLANK_MAX_WAITS) {
            if (!wait_one_vblank_bounded()) {
                ++s_gsp_timeouts;
            }
            ++waits;
        }
        /* On timeout, stop waiting: the tick proceeds and the resync
         * threshold catches the schedule up if the display really stalled. */
    } else {
#ifndef HGSS_PROFILE_OFF
        ++s_late_vblanks;
#endif
    }
    ++s_emulated;
    ++s_vblank_count;
    kj_perf_vblank_end();
    return true;
}

static void ctr_teardown(void) {
    kj_audio_exit();
    kj_renderer_exit();
    kj_log_shutdown();
    romfsExit();
    gfxExit();
}

void kj_ctr_terminate(void) {
    kj_log("[app] terminating after %lu V-blanks (%lu GSP wait timeouts)%s",
           (unsigned long)s_vblank_count, (unsigned long)s_gsp_timeouts,
           s_closing ? " (close requested)" : "");
    ctr_teardown();
    exit(0);
}

static void restore_forwarder_loader(int argc, char **argv) {
    const char *const prefix = kj_port.forwarder_prefix;
    const size_t prefix_length = strlen(prefix);
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], prefix, prefix_length) == 0) {
            const char *value = argv[i] + prefix_length;
            char *end;
            unsigned long long tid = strtoull(value, &end, 16);
            s64 version;
            if (*value && *end == '\0' && tid &&
                R_SUCCEEDED(svcGetSystemInfo(&version, 0x10000, 0))) {
                *(volatile u64 *)(OS_SHAREDCFG_VADDR + 0x808) = (u64)tid;
            }
            break;
        }
    }
}

/* D3 soft reset (APT CHAINLOAD). aptSetChainloaderToSelf() is libctru's
 * documented relaunch-to-self: on normal exit aptExit() performs
 * APT_PrepareToDoApplicationJump + APT_DoApplicationJump. hb:ldr keeps the
 * 3DSX target and argv, so the relaunched process gets the forwarder's
 * restore argument again; calling restore_forwarder_loader with the saved
 * argv here keeps the shared loader config consistent across the jump. */
static bool ctr_apt_chainload_self(void) {
    u64 program_id;
    const Result r = APT_GetProgramID(&program_id);

    if (R_FAILED(r)) {
        kj_log("[app] soft reset: APT_GetProgramID failed (%08lx); exiting to HOME",
               (unsigned long)r);
        return false;
    }
    aptSetChainloaderToSelf();
    kj_log("[app] soft reset: chainloading title %016llx", (unsigned long long)program_id);
    return true;
}

void kj_ctr_relaunch(void) {
    /* OS_ResetSystem reaches here on the game thread, never in the aptHook.
     * Pending suspend/restore flags belong to the outgoing process; P1's
     * suspend handling stays on the game thread and is untouched. */
    s_apt_events = 0;
    restore_forwarder_loader(s_argc, s_argv);
    const bool chainload = ctr_apt_chainload_self();
    kj_log("[app] soft reset%s", chainload ? "" : " (APT unavailable, exit to HOME)");
    ctr_teardown();
    exit(0);
}

int main(int argc, char **argv) {
    s_argc = argc;
    s_argv = argv;
    restore_forwarder_loader(argc, argv);

    /* O3DS baseline: run at 268 MHz without the L2 even on a New 3DS. */
    osSetSpeedupEnable(false);

    /* Exactly one hook, registered before any long setup; HOME must work
     * from the first frame onward. */
    aptHook(&s_apt_cookie, apt_lifecycle_hook, NULL);
    aptSetHomeAllowed(true);

    const kj_paths *paths = kj_paths_init();
    kj_log_init(paths->log_file);
    {
        char crash[128];
        snprintf(crash, sizeof(crash), "%s/logs/crash.txt", paths->root);
        kj_crash_init(crash);
    }
    bool is_new = false;
    APT_CheckNew3DS(&is_new);
    kj_log("[app] %s %s (%s), %s, %s", kj_port.name, KJ_BUILD_ID, kj_ds_edition_name(),
           paths->bundled ? "installed title (RomFS pack)" : "homebrew (SD pack)",
           is_new ? "New 3DS hardware held at O3DS clock" : "Old 3DS");
#ifdef KJ_CRASH_TEST
    kj_crash_test_trigger();
#endif

/* Development-only SD input overrides: a stray script.txt on SD can drive
 * the pad, freeze at an end: mark, and turn off culling through debug:. The
 * shipping default is closed; only a build with KJ_DEV_BUILD loads either
 * file, so release builds never parse them. */
#ifdef KJ_DEV_BUILD
    {
        char script[128];
        snprintf(script, sizeof(script), "%s/script.txt", paths->root);
        kj_script_load(script);
        snprintf(script, sizeof(script), "%s/wide_layouts.txt", paths->root);
        kj_layout_override_load(script);
    }
#endif
    {
        /* Read once, before any renderer state is created (Task 2). */
        char config[128];
        kj_field_scale want, effective;
        snprintf(config, sizeof(config), "%s/config.txt", paths->root);
        kj_config_load(config, &want, &effective);
        snprintf(config, sizeof(config), "%s/cheats", paths->root);
        kj_cheats_load(config, kj_ds_edition_name(), (uint32_t)svcGetSystemTick());
    }
    if (kj_port.start != NULL) {
        kj_port.start(paths->root);
    }
    gfxInitDefault();
    gfxSet3D(false);
    LightEvent_Init(&s_vblank_event, RESET_ONESHOT);
    gspSetEventCallback(GSPGPU_EVENT_VBlank0, vblank_callback, NULL, false);
    loading_screen();

    const char *pack_error = kj_ds_open_pack(paths->pack_file, paths->manifest_file);
    if (pack_error != NULL) {
        char detail[512];
        snprintf(detail, sizeof(detail), "%s\n\nExpected:\n%s\n%s", pack_error, paths->pack_file,
                 paths->manifest_file);
        gfxExit();
        fatal_screen("The game data pack could not be opened.", detail);
    }

    if (!kj_renderer_init()) {
        gfxExit();
        fatal_screen("The GPU renderer could not start.", "See the log for details.");
    }
    kj_input_init();
    if (!kj_audio_init()) {
        kj_log("[app] audio unavailable (is the DSP firmware dumped?); continuing silent");
        console_notice("Audio unavailable (is the DSP firmware dumped?); continuing silent.");
    }
    if (!kj_save_backend_init(paths)) {
        gfxExit();
        fatal_screen("The save storage could not be opened.", paths->save_file);
    }

    kj_game_settings settings;
    memset(&settings, 0, sizeof(settings));
    {
        static const char name[] = "Player";
        for (unsigned i = 0; name[i] != '\0'; ++i) {
            settings.nickname[i] = (uint16_t)name[i];
        }
    }
    settings.language = 1; /* English */
    settings.birth_month = 1;
    settings.birth_day = 1;
#ifndef HGSS_PROFILE_OFF
    /* PMU self-test before any game work: known code footprints must show
     * the documented miss shape, or this run's PMU numbers are invalid. */
    kj_perf_pmu_selftest();
    {
        /* Calibration: ticks for a loop of known instruction count (4 per
         * iteration: add, subs, bne + one store), to read emulator timing. */
        volatile u32 sink = 0;
        u32 acc = 0;
        const u64 t0 = svcGetSystemTick();
        for (u32 i = 1000000; i != 0; --i) {
            acc += i;
            sink = acc;
        }
        const u64 t1 = svcGetSystemTick();
        kj_log("[calib] 1M-iteration loop: %llu ticks (%.2f ticks/iteration)",
               (unsigned long long)(t1 - t0), (double)(t1 - t0) / 1000000.0);
        (void)sink;
    }
#endif
    s_base = C3D_FrameCounter(0);
    kj_log("[app] starting the game");
    kj_game_main(&settings);
    return 0;
}
