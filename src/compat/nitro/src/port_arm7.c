/*
 * Virtual ARM7 service registration. Always call before initializing
 * CARD / RTC / PM / TP from the original NitroSDK.
 */
#include "runtime/kj_port.h"

#include <nitro.h>
#include <nitro_port.h>

#include <time.h>

extern void NitroPort_RtcSetEpoch(int64_t epoch_seconds);
extern void NitroPort_HandleCard(int tag, u32 data, BOOL err);
extern void NitroPort_HandleRtc(int tag, u32 data, BOOL err);
extern void NitroPort_HandlePm(int tag, u32 data, BOOL err);
extern void NitroPort_HandleTp(int tag, u32 data, BOOL err);
extern void NitroPort_HandleSound(int tag, u32 data, BOOL err);
extern void NitroPort_ResetPmState(void);
extern void NitroPort_ResetTouchState(void);
extern void NitroPort_ResetSoundState(void);

void NitroPort_InitArm7Services(void) {
    static BOOL initialized;
    int64_t offset_seconds;
    int64_t epoch_seconds;

    if (initialized) {
        return;
    }
    initialized = TRUE;

    /* Earliest boot point where kj_port and the save path are both ready:
     * main.c installs the save path before calling kj_game_main, which
     * calls this just before NitroMain. The port owns the save format; the
     * engine only gets the offset in seconds. */
    offset_seconds = 0;
    epoch_seconds = (int64_t)time(NULL);
    if (kj_port.save_rtc_offset != NULL && kj_port.save_rtc_offset(&offset_seconds)) {
        epoch_seconds -= offset_seconds;
    }
    NitroPort_RtcSetEpoch(epoch_seconds);

    PXI_Init();
    NitroPort_ResetPmState();
    NitroPort_ResetTouchState();
    NitroPort_ResetSoundState();
    /* The original backup SPI service uses the FS tag, not CARD. */
    NitroPort_SetArm7Handler(PXI_FIFO_TAG_FS, NitroPort_HandleCard);
    NitroPort_SetArm7Handler(PXI_FIFO_TAG_RTC, NitroPort_HandleRtc);
    NitroPort_SetArm7Handler(PXI_FIFO_TAG_PM, NitroPort_HandlePm);
    NitroPort_SetArm7Handler(PXI_FIFO_TAG_TOUCHPANEL, NitroPort_HandleTp);
    /* Silent for now: takes the sound library's requests so it never runs
     * out of commands (port_snd.c). */
    NitroPort_SetArm7Handler(PXI_FIFO_TAG_SOUND, NitroPort_HandleSound);
}
