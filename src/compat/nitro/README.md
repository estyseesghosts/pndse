# libnitro

Nintendo's NitroSDK (the DS system library the game is built on), compiled
with GCC so it runs on the 3DS.

Every NitroSDK function the game calls exists in the library: the game's
program links against it.

## How it fits together

```
 game code  ─►  NitroSDK (Nintendo's C, patched)  ─►  "DS hardware"
                                                       │
                       ┌───────────────────────────────┤
                       ▼                               ▼
         memory blocks standing in for       the port's software versions
         DS registers, RAM, VRAM, OAM        of hardware that does things:
         (src/port_ioreg.c, port_memory.c)   CPU state, interrupts, divider,
                                             BIOS, the ARM7 link
```

Everything is switched on by one define, `SDK_PORT_3DS`. The port's patches
to the SDK only change behaviour when it's set, so the patched SDK still
builds the original game with Metrowerks. (The patch series itself lives in
the port, not in this repository; see `../common.mk`.)

## What's real and what's stubbed

**Real: works like the DS**

| Area | What | Where |
|---|---|---|
| Math | fixed point, trig, vectors, matrices (27 functions translated from assembly), CRC, MD5, SHA-1, HMAC | SDK + `src/dgt.c` |
| Divider and square root | the DS maths chip in software, including division by zero | `src/port_cp.c` |
| Memory | copy, fill, atomic swap | `src/mi_memory.c`, `mi_swap.c` |
| Decompression | LZ77 (both formats), run-length, Huffman, diff filters, bit unpacking. Checked against Nintendo's own compressors | `src/mi_uncompress.c` |
| CPU state | interrupt enable/disable, CPU mode | SDK `os_system.c` (patched) |
| Interrupts | IE/IF/IME rules, dispatch to the game's handlers, lowest first, in the CPU's interrupt mode; masked while a handler runs; pending ones taken as soon as the CPU unmasks them | SDK `os_irqHandler.c` (patched), `src/port_os.c` |
| Threads | NitroSDK's own scheduler, unchanged. Each SDK thread is played by a thread of the machine (3DS or POSIX), one running at a time, handed over where the SDK saves and loads contexts; a switch an interrupt asks for happens at its end, as on the DS. Each thread keeps its interrupt state and divider operands | `src/port_thread.c`, `src/platform/` |
| Timers | the four hardware timers counted from a real clock: reload, prescaler, cascade, overflow interrupts (none lost). The SDK's tick and alarms (`OS_Sleep`) and the game's own timer work. V-count follows the clock | `src/port_timer.c`, SDK `timer.h`, `os_tick.c` (patched) |
| Overlays | all linked into the program; `FS_LoadOverlay` and co. describe each overlay and reset its data on loading, as reading it from the cartridge did, then run its static initializers (`NitroStaticInit`). The program gives the port the overlays' data sections and tables of static initializers (`NitroPort_SetOverlays`) | `src/port_overlay.c`, SDK `fs_overlay.c` (patched) |
| Firmware state | the cartridge header, the user's settings (name, birthday, language, touch calibration), MAC address, buttons and lid, in DS memory where the game reads them | `src/port_boot.c` |
| DMA | immediate and 3D-FIFO transfers run at once, V-blank transfers at V-blank; completion interrupts and callbacks. H-blank, display, card and cartridge timings are reported as not implemented | `src/port_dma.c`, SDK `mi_dma.c` (patched) |
| Waiting for V-blank | `OS_Halt` advances one frame: calls the port's frame hook, starts V-blank (V-blank DMAs) and requests its interrupt, taken if the CPU has interrupts on | `src/port_os.c` |
| Memory map | DS main RAM (8 MB), ITCM, DTCM, WRAM, palettes, OAM, VRAM as memory blocks | `src/port_memory.c` |
| Heaps and arenas, lock IDs, alarms, messages, mutexes | Nintendo's C on top of the above | SDK |
| BIOS calls | CpuSet, CpuFastSet, CRC-16, square root, divide, decompression | `src/svc.c` |
| GBA slot | reports "no cartridge", which is correct on a 3DS (no Pal Park) | `src/ctrdg.c` |
| The ARM7 link (PXI) | message routing between the game's libraries and port handlers; answers arrive through the receive FIFO's interrupt, as on the DS | `src/pxi.c` |
| Virtual ARM7: card backup, RTC, PM and touch | save-card SPI requests, BCD local clock, PMIC replies, shared touch samples and autosampling | `src/port_arm7.c`, `port_card.c`, `port_rtc.c`, `port_pm.c`, `port_tp.c` |

Drawing is not here. `src/runtime` decodes the geometry commands and copies the
2D state for each picture, and `src/graphics` draws both on the GPU.

**Not yet: hooks are in place, the behaviour comes in later steps**

| Area | Today | Comes with |
|---|---|---|
| ARM7 services: sound | second, prefixed build of the original ARM7 sound sequencer; plain-C 16-channel PCM/ADPCM/PSG/noise and capture mixer; audio-clock timers, PXI commands and alarms (`src/port_snd.c`, `port_sound_chip.c`) | remaining chip accuracy |
| ARM7 services: microphone, wireless | not yet emulated | one service per PXI tag |
| `OS_ResetSystem` (soft reset) | stores the reset parameter, then the program reports it and stops | restarting the game in place |
| Cartridge ROM filesystem (`FS_`) | read-only `rom:` archive backed by the user's libpak data pack, with file-ID and manifest-based path access | directory listing and other archives, if the game needs them |

**Nothing to do on the 3DS:** caches, tightly-coupled memory and the
protection unit (`src/port_os.c`) are configuration for the DS's ARM946 CPU;
they're accepted and ignored. Timing delays (`OS_SpinWait`, `SVC_WaitByLoop`)
return straight away.

**Not built**, because the game doesn't use them: download play (mb), gesture
recognition (prc), wireless voice (wvr), the China-edition boot screen,
streaming decompression, and a few debug libraries. See the `Makefile`.

## Virtual ARM7 sound driver and software sound chip

The port builds a **separate SDK_ARM7 copy** of Nintendo's pinned sound
driver (`libraries/snd/src/ARM7/` and its shared sources), then uses a
symbol-remapping table to prefix its exported functions/variables with
`N7_`. The game keeps its original ARM9 `SND_*` APIs unchanged.

`src/port_snd.c` accepts the original PXI SOUND command lists, executes
them in the genuine ARM7 sequencer/voice allocator, advances it at an
audio-rate-based 2,728 microsecond interval, and updates
`SNDSharedWork`. Alarms are dispatched back to the ARM9 from
`NitroPort_SoundPumpReplies()`, never by using the original game-thread
scheduler from the audio side.

`src/port_sound_chip.c` is separate, portable C: 16 channels of PCM8,
PCM16, IMA-ADPCM, square waves and noise, playback timer, volume, shift,
pan, master volume and two capture buffers. It produces interleaved
signed 16-bit stereo at 32,768 Hz. No DSP/libctru headers are needed
for PC unit tests. Source wave buffers are private game/runtime memory;
neither ROM files nor actual sound assets are in this repository.

`src/audio` plays the result through NDSP. If NDSP cannot start, most
often because `sdmc:/3ds/dspfirm.cdc` is missing, it logs that sound is
unavailable and runs the audio clock on a silent thread.

This isn't a promise of exact hardware-level audio fidelity. Mix/capture
timing and long-run game playback still need Azahar/console comparison.

## Virtual ARM7 services (card, RTC, power, touch)

Call this once **before** the original NitroSDK initializes CARD, RTC, PM
or TP (typically just after bringing up the portable platform):

```c
#include <nitro_port.h>

NitroPort_SetSavePath("sdmc:/3ds/platinum/platinum.sav");
NitroPort_InitArm7Services();
```

The save file is **private, raw 512 KiB FLASH data** (the same bytes as
an emulator `.sav`), created as 0xFF if it does not exist. Every successful
write or erase calls `fflush()` before the original CARD API reports
completion. Existing saves must be exactly 512 KiB; an invalid or unreadable
image causes `CARD_IdentifyBackup` to fail rather than truncating it.
The 3DS main program must mount the SD stdio filesystem before using an
`sdmc:` path. The host uses an ordinary filesystem path.

Each 3DS frame, forward touch-screen input in **DS bottom-screen coordinates**:

```c
NitroPort_SetTouch(touch_down, x_0_to_255, y_0_to_191);
```

With TP autosampling enabled this also emits the sampling notification the
original ARM9 SDK uses to update its ring buffer. The RTC uses the platform
C library's `localtime()`, so the 3DS clock/time zone must be configured
by the hosting application.

The services answer the way the ARM7 does: through the receive FIFO's
interrupt, so a reply is taken as soon as the game has interrupts enabled
(at once if it has, otherwise when it re-enables them). The card library runs
its tasks on its own thread, as on the DS. The PMIC returns battery OK and
tracks backlight/sound state but does **not** physically power off the console.
Other ARM7 tags (including wireless) remain unimplemented.

## Read the player's ROM data pack through NitroSDK

The SDK `rom:` archive now uses the portable C libpak reader instead of DS
cartridge hardware. It preserves the original `FSFile` API: open by path or
original NitroFS file ID, read a slice, seek, get file length, and close.
Overlays don't come from the pack: their code is linked into the program
(see the table above).

**Why a manifest sidecar?** The v1 pack intentionally stores only file IDs,
not paths. For path-based `FS_OpenFile` the port reads the *small* original
`data_pack/manifest.json` alongside `platinum3ds.pak`. Neither the full ROM
nor the full pack is loaded into RAM. Copy both files privately to the SD card
(or point at both files on a PC), and use a matching build ID:

```c
#include <nitro/fs.h>
#include <nitro_port_fs.h>

FS_Init(FS_DMA_NOT_USE);
if (NitroPort_OpenPak("sdmc:/3ds/pokeplatinum/platinum3ds.pak",
                      "sdmc:/3ds/pokeplatinum/manifest.json",
                      "platinum-nitrofs-1") != PAK_OK) {
    /* Stop initialization: wrong pack, unsupported ROM, or missing sidecar. */
}

/* After all open FSFile handles have been closed: */
NitroPort_ClosePak();
FS_End();
```

Mount/initialize the SD filesystem first on the 3DS, so its `sdmc:`
stdio device is available. Host tests use standard paths. File IDs remain
sparse and are not renumbered. Writes and direct cartridge offsets are
intentionally unsupported; the archive never pretends to have the DS's ROM
header, overlay table, FAT or FNT in the pack. The caller must close any
FS handles before replacing or closing a mounted pack.

## "Not implemented" reports

Anything the port can't do yet calls `NitroPort_Unimplemented("...")`, which
logs one line the first time, for example:

```
[nitro] not implemented: ARM7 service: microphone
```

When the game first runs, these lines are the to-do list.

## Building

A port's own build runs this Makefile with `TARGET=3ds`, after the port's
`tools/game/bootstrap.py` has fetched the SDK. The engine's host tests cover
`port_save_import.c` and the per-line registers.
