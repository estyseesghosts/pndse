/*
 * kj_port.h: what the engine needs to know about the game it runs.
 *
 * Each port defines `kj_port` and the functions below in its own src/game.
 * Fixed-width C types only: both sides of the bridge include this.
 */
#ifndef KJ_RUNTIME_KJ_PORT_H
#define KJ_RUNTIME_KJ_PORT_H

#include "kj_bridge.h"

#include <stdbool.h>
#include <stdint.h>

/* Everything is constant for the program's life. */
typedef struct kj_port_desc {
    const char *name;             /* the program's: log banner, error screen */
    const char *sd_root;          /* its folder, sdmc:/3ds/<name> */
    const char *forwarder_prefix; /* the launch argument its forwarder passes */

    const char *edition;       /* names the pack, save and log files */
    const char *pack_build_id; /* the pack builder ID the program expects */

    /* The cartridge header, as far as the game and the SDK read it. */
    char rom_title[12];
    char rom_game_code[4];
    uint8_t rom_version;
    /* The game stores the console's MAC address in the save and compares it
     * on load: one fixed address keeps every save "from this DS". */
    uint8_t mac_address[6];

    /* The battle's gauges move out to the wide screen's edges. */
    bool wide_battle_gauges;

    /* Present one new picture per two one-VBlank publishes (30 Hz) when the
     * game publishes at 60 Hz. Off by default: every publish may show. */
    bool thirty_hz_pictures;

    /* 3DS side, optional (NULL: the port has none). `start` runs once the
     * SD folder is known. `draw_lower_screen` replaces the DS's lower screen
     * for a picture when it returns true. */
    void (*start)(const char *sd_root);
    bool (*draw_lower_screen)(const kj_frame_input *in, int engine);

    /* Optional: decode this port's save and write its RTC offset in SECONDS
     * (host wall clock minus the game's clock) to *out_seconds, returning
     * true. Returns false when absent, unknown or undecodable. Called once
     * at boot after the save path is installed; an unset hook freezes the
     * RTC at the boot wall clock. */
    bool (*save_rtc_offset)(int64_t *out_seconds);

    /* Optional: called at the OS_Terminate seam, after NitroPort_CardFlush
     * and before kj_ctr_terminate. A port that shows an in-game error screen
     * stays in its own loop and never returns; returning falls through to the
     * engine's normal terminate (teardown and exit). NULL: unchanged exit. */
    void (*on_terminate)(void);
} kj_port_desc;

extern const kj_port_desc kj_port;

/* The KJ_SCREEN_* ID of the application whose init function is `init`. */
uint32_t kj_port_classify_screen(const void *init);

#endif
