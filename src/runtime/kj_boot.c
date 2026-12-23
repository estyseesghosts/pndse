/*
 * kj_boot.c: what the DS firmware and cartridge loader did before the
 * game's NitroMain, on the DS side of the bridge.
 *
 * Writes the cartridge header and firmware settings the SDK reads, hands the
 * compat layer the overlay table, registers the virtual ARM7 services and
 * runs the original NitroMain. Everything about one game comes from kj_port.
 */

#include "kj_bridge.h"
#include "kj_g3_dl_trust.h"
#include "kj_port.h"
#include "kj_vram_watch.h"

#include <nitro.h>
#include <nitro_port.h>
#include <nitro_port_fs.h>
#include <string.h>

extern const NitroPortOverlay gPortOverlays[]; /* gen/overlay_table.c */
extern const u32 gPortOverlayCount;

/* The program image: a .3dsx loads at 0x00100000 and its data and bss (about
 * 25 MB in all) hold both the DS main memory (NitroPort_MainMem) and the
 * game's static buffers, such as the field's map models. Heap and linear
 * memory start far above it. */
#define KJ_IMAGE_BASE 0x00100000u
#define KJ_IMAGE_WATCH_BYTES 0x02000000u

/* port_memory.c: banks A..I in LCDC order */
#define KJ_LCDC_VRAM_BYTES 0xA4000u
extern unsigned char NitroPort_LcdcVram[KJ_LCDC_VRAM_BYTES];

void NitroMain(void);

#define ROM_HEADER_SIZE 0x200
#define ROM_TITLE_OFFSET 0x00
#define ROM_GAME_CODE_OFFSET 0x0C
#define ROM_MAKER_CODE_OFFSET 0x10
#define ROM_DEVICE_SIZE_OFFSET 0x14
#define ROM_VERSION_OFFSET 0x1E

const char *kj_ds_edition_name(void) {
    return kj_port.edition;
}

const char *kj_ds_pack_build_id(void) {
    return kj_port.pack_build_id;
}

bool kj_ds_set_save_path(const char *path) {
    return NitroPort_SetSavePath(path) ? true : false;
}

const char *kj_ds_open_pack(const char *pak_path, const char *manifest_path) {
    switch (NitroPort_OpenPak(pak_path, manifest_path, kj_port.pack_build_id)) {
    case PAK_OK:
        return NULL;
    case PAK_ERR_IO:
        return "cannot read the data pack or its manifest";
    case PAK_ERR_FORMAT:
        return "the data pack or its manifest is damaged, or they do not belong together";
    case PAK_ERR_VERSION:
        return "the data pack was made by a different version of the pack builder";
    case PAK_ERR_BUILD_ID:
        return "the data pack is for the other edition (wrong build ID)";
    case PAK_ERR_ROM_SHA1:
        return "the data pack was made from a ROM this version does not support";
    case PAK_ERR_MEMORY:
        return "out of memory opening the data pack";
    default:
        return "cannot open the data pack";
    }
}

void kj_game_main(const kj_game_settings *settings) {
    static u8 header[ROM_HEADER_SIZE];
    NitroPortFirmware firmware;

    memset(header, 0, sizeof(header));
    memcpy(header + ROM_TITLE_OFFSET, kj_port.rom_title, sizeof(kj_port.rom_title));
    memcpy(header + ROM_GAME_CODE_OFFSET, kj_port.rom_game_code, sizeof(kj_port.rom_game_code));
    memcpy(header + ROM_MAKER_CODE_OFFSET, "01", 2);
    header[ROM_DEVICE_SIZE_OFFSET] = 10; /* 128 MB card */
    header[ROM_VERSION_OFFSET] = kj_port.rom_version;

    memset(&firmware, 0, sizeof(firmware));
    firmware.romHeader = header;
    firmware.romHeaderSize = sizeof(header);
    firmware.nickname = settings->nickname;
    firmware.language = settings->language;
    firmware.birthMonth = settings->birth_month;
    firmware.birthDay = settings->birth_day;
    firmware.favoriteColor = settings->favorite_color;
    memcpy(firmware.macAddress, kj_port.mac_address, sizeof(kj_port.mac_address));
    firmware.rtcOffset = 0;
    NitroPort_BootFirmware(&firmware);

    NitroPort_SetOverlays(gPortOverlays, gPortOverlayCount);
    NitroPort_InitArm7Services();
    kj_g3_dl_trust_init((const void *)KJ_IMAGE_BASE, KJ_IMAGE_WATCH_BYTES);
    kj_vram_watch_init(NitroPort_LcdcVram, KJ_LCDC_VRAM_BYTES);

    NitroPort_Log("[kj] starting %s", kj_port.edition);
    NitroMain();
    NitroPort_Log("[kj] NitroMain returned");
    OS_Terminate();
    for (;;) {
    }
}
