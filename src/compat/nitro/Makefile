# ---------------------------------------------------------------------------
# libnitro: Nintendo's NitroSDK, compiled with GCC for the 3DS (and for PC,
# so it can be unit tested).
#
#   make                 build for PC and run the tests     (TARGET=host)
#   make TARGET=host32   same, as a 32-bit program (needs gcc-multilib)
#   make TARGET=3ds      build the library for the 3DS's ARM11 (needs devkitARM)
#   make clean
#
# The SDK sources come from build/NitroSDK (run tools/bootstrap.py first).
# Our changes to them are in patches/NitroSDK/; code that replaces parts of
# the SDK entirely is in src/ here.
# ---------------------------------------------------------------------------

include ../common.mk

OUT      := build/$(TARGET)$(BUILD_SUFFIX)
GEN      := $(OUT)/gen

# --- Sources ---------------------------------------------------------------

# NitroSDK files compiled as they are (with our patches applied): every
# ARM9 source of the libraries the game uses.
SDK_SRCS := \
	card/src/card_common.c \
	card/src/card_spi.c \
	card/src/card_backup.c \
	card/src/card_rom.c \
	card/src/card_request.c \
	card/src/card_pullOut.c \
	cp/src/cp_context.c \
	fs/src/fs_command.c \
	fs/src/fs_command_default.c \
	fs/src/fs_archive.c \
	fs/src/fs_file.c \
	fs/src/fs_rom.c \
	fs/src/fs_mem.c \
	fs/src/fs_overlay.c \
	fx/src/fx_sincos.c \
	fx/src/fx_mtx22.c \
	fx/src/fx_mtx33.c \
	fx/src/fx_mtx43.c \
	fx/src/fx_mtx44.c \
	fx/src/fx_cp.c \
	fx/src/fx_vec.c \
	fx/src/fx_trig.c \
	fx/src/fx_atan.c \
	fx/src/fx_atanidx.c \
	fx/src/fx.c \
	fx/src/fx_asinacosidx.c \
	gx/src/gx.c \
	gx/src/gxstate.c \
	gx/src/gx_vramcnt.c \
	gx/src/gx_bgcnt.c \
	gx/src/g2.c \
	gx/src/g3b.c \
	gx/src/g3c.c \
	gx/src/g3imm.c \
	gx/src/g3x.c \
	gx/src/g3_util.c \
	gx/src/gx_load2d.c \
	gx/src/gx_load3d.c \
	gx/src/g3.c \
	gx/src/gxasm.c \
	math/src/math.c \
	math/src/dgt.c \
	math/src/crc.c \
	math/src/checksum.c \
	math/src/fft.c \
	mi/src/mi_wram.c \
	mi/src/mi_dma.c \
	mi/src/mi_dma_hblank.c \
	mi/src/mi_dma_vblank.c \
	mi/src/mi_dma_mainmem.c \
	mi/src/mi_dma_gxcommand.c \
	mi/src/mi_byteAccess.c \
	mi/src/mi_stream.c \
	mi/src/mi_card.c \
	mi/src/mi_dma_card.c \
	mi/src/mi_compress.c \
	mi/src/mi_exMemory.c \
	mi/src/mi_init.c \
	mi/src/mi_cache.c \
	os/src/os_irqHandler.c \
	os/src/os_irqTable.c \
	os/src/os_interrupt.c \
	os/src/os_spinLock.c \
	os/src/os_printf.c \
	os/src/os_thread.c \
	os/src/os_context.c \
	os/src/os_emulator.c \
	os/src/os_message.c \
	os/src/os_mutex.c \
	os/src/os_init.c \
	os/src/os_arena.c \
	os/src/os_alloc.c \
	os/src/os_timer.c \
	os/src/os_tick.c \
	os/src/os_alarm.c \
	os/src/os_valarm.c \
	os/src/os_system.c \
	os/src/os_profile.c \
	os/src/os_ownerInfo.c \
	os/src/os_vramExclusive.c \
	os/src/os_argument.c \
	os/src/os_entropy.c \
	os/src/os_terminate_proc.c \
	rtc/src/external.c \
	rtc/src/internal.c \
	rtc/src/convert.c \
	snd/src/snd_interface.c \
	snd/src/snd_main.c \
	snd/src/snd_command.c \
	snd/src/snd_alarm.c \
	snd/src/snd_work.c \
	snd/src/snd_util.c \
	snd/src/snd_bank.c \
	snd/src/snd_data.c \
	spi/src/tp.c \
	spi/src/mic.c \
	spi/src/pm.c \
	std/src/std_string.c \
	std/src/std_sprintf.c \
	std/src/std_unicode.c \
	wbt/src/wbt_context.c \
	wbt/src/wbt_api.c \
	wfs/src/wfs_format.c \
	wfs/src/wfs_server.c \
	wfs/src/wfs_client.c \
	wfs/src/wfs_archive.c \
	wfs/src/wfs_thread.c \
	utest/src/utest_assert.c \
	utest/src/utest_cui.c \
	utest/src/utest_main.c \
	wm/src/wm_system.c \
	wm/src/wm_sync.c \
	wm/src/wm_standard.c \
	wm/src/wm_mp.c \
	wm/src/wm_dcf.c \
	wm/src/wm_ds.c \
	wm/src/wm_ks.c \
	wm/src/wm_etc.c

# Not built, because the game doesn't use them: mb (download play),
# ctrdg (GBA slot, answered by src/ctrdg.c instead), prc (gesture recognition),
# wvr, env, ext, os/src/os_china.c (China-edition boot screen) and
# math/src/qsort.c. pad and exi are ARM7-only. utest is built because the
# SDK's own self-tests (in os_thread.c) refer to it.
#
# Replaced by our own C in src/:
#   mi/src/mi_memory.c, mi_swap.c, mi_uncompress.c  (Metrowerks assembly only)
#   os/src/os_cache.c, os_tcm.c, os_protection*.c   (DS CPU setup: nothing to do) -> port_os.c
#   os/src/os_exception.c, os_reset.c               (mostly assembly)            -> port_os.c
#   pxi/src/pxi_fifo.c, pxi_init.c                  (the ARM7 link)              -> pxi.c
#   dgt/prebuilt/libdgt.a                           (MD5/SHA-1, a binary)        -> dgt.c
#   the divider/square-root hardware                                             -> port_cp.c
# Not built: mi/src/mi_uncomp_stream.c (streaming decompression; assembly only,
# and the game doesn't use it).

# A second, genuine ARM7 build of the pinned SDK sound driver. These objects
# are compiled with SDK_ARM7, not SDK_ARM9, then ALL their global definitions
# and cross-object references are renamed with objcopy --redefine-syms. This
# avoids duplicate SND_Init/SNDi_Work/etc and retains the exact ARM7 engine.
ARM7_SOUND_SRCS := \
 snd/src/ARM7/snd_global.c \
 snd/src/ARM7/snd_channel.c \
 snd/src/snd_util.c \
 snd/src/snd_main.c \
 snd/src/ARM7/snd_capture.c \
 snd/src/ARM7/snd_exchannel.c \
 snd/src/ARM7/snd_seq.c \
 snd/src/ARM7/snd_midiplayer.c \
 snd/src/snd_bank.c \
 snd/src/snd_work.c \
 snd/src/snd_alarm.c \
 snd/src/snd_command.c \
 snd/src/snd_data.c
ARM7_RAW := $(ARM7_SOUND_SRCS:%.c=$(OUT)/arm7_raw/%.o)
ARM7_OBJS := $(ARM7_SOUND_SRCS:%.c=$(OUT)/arm7_renamed/%.o)
ARM7_MAP := $(GEN)/arm7_sound_redefine.syms

PORT_SRCS := $(wildcard src/*.c)

# Threads, signals and the clock come from the machine (src/port_platform.h).
ifeq ($(TARGET),3ds)
PORT_SRCS += src/platform/3ds.c
else
PORT_SRCS += src/platform/host.c
endif

SDK_OBJS  := $(SDK_SRCS:%.c=$(OUT)/sdk/%.o)
PORT_OBJS := $(PORT_SRCS:src/%.c=$(OUT)/port/%.o)
# Embed the *same* portable libpak implementation in libnitro.a. NitroSDK
# callers already link libnitro, so we don't force a new linker dependency on
# every native game/smoke-test target while still using the C libpak API.
PAK_READER_OBJ := $(OUT)/port/pak_reader.o
PORT_OBJS += $(PAK_READER_OBJ)
LIB       := $(OUT)/libnitro.a

# --- Flags -----------------------------------------------------------------

# Compiler, target and SDK configuration: see ../common.mk.
CFLAGS := $(PORT_CFLAGS) $(SDK_INCLUDES) -I../pak/include
ifeq ($(HGSS_PALETTE_HASH),1)
  CFLAGS += -DHGSS_PALETTE_HASH=1
endif
ifeq ($(HGSS_GX3D_HOTLOOP),1)
  CFLAGS += -DHGSS_GX3D_HOTLOOP=1
endif
ifeq ($(HGSS_GX3D_LISTCACHE),1)
  CFLAGS += -DHGSS_GX3D_LISTCACHE=1
endif
ifeq ($(HGSS_GX3D_STATEDEDUP),1)
  CFLAGS += -DHGSS_GX3D_STATEDEDUP=1
endif
ifeq ($(HGSS_GX3D_FUSEHASH),1)
  CFLAGS += -DHGSS_GX3D_FUSEHASH=1
endif
ifeq ($(HGSS_GX3D_LAZYINSERT),1)
  CFLAGS += -DHGSS_GX3D_LAZYINSERT=1
endif
ifeq ($(HGSS_GX3D_BG3SLOT),1)
  CFLAGS += -DHGSS_GX3D_BG3SLOT=1
endif
ifeq ($(HGSS_SND_ADPCM),1)
  CFLAGS += -DHGSS_SND_ADPCM=1
endif
# Decoded-ADPCM cache verify mode: every cached block also decoded live and
# compared ([sndcache] verify_mismatch in profile builds).
ifeq ($(HGSS_SND_VERIFY),1)
  CFLAGS += -DNITRO_SOUND_ADPCM_VERIFY=1
endif
ifeq ($(HGSS_A0_DIAG),1)
  CFLAGS += -DHGSS_A0_DIAG=1
endif

# --- Rules -----------------------------------------------------------------

.PHONY: all lib test clean replay

ifeq ($(IS_HOST),yes)
all: test
else
all: lib
endif

lib: $(LIB)

$(GEN)/nitro/fx/fx_const.h: $(SDK)/gen/nitro/fx/fx_const.csv $(SDK)/gen/nitro/fx/gen_fx_const.py
	@mkdir -p $(dir $@)
	python3 $(SDK)/gen/nitro/fx/gen_fx_const.py $< $@

$(OUT)/sdk/%.o: $(SDK)/libraries/%.c $(GEN)/nitro/fx/fx_const.h
	@mkdir -p $(dir $@)
	@echo "  CC  $(notdir $<)"
	@MSYS2_ARG_CONV_EXCL="$(MSYS2_ARG_CONV_EXCL);-MQ" $(CC) $(CFLAGS) -MMD -MP -MQ"$@" -c $< -o $@

$(OUT)/port/%.o: src/%.c $(GEN)/nitro/fx/fx_const.h
	@mkdir -p $(dir $@)
	@echo "  CC  $(notdir $<)"
	@MSYS2_ARG_CONV_EXCL="$(MSYS2_ARG_CONV_EXCL);-MQ" $(CC) $(CFLAGS) -MMD -MP -MQ"$@" -c $< -o $@

# The 3DS platform layer uses libctru (and none of the SDK's headers).
DEVKITPRO ?= /opt/devkitpro
$(OUT)/port/platform/3ds.o: src/platform/3ds.c src/port_platform.h
	@mkdir -p $(dir $@)
	@echo "  CC  platform/3ds.c"
	@MSYS2_ARG_CONV_EXCL="$(MSYS2_ARG_CONV_EXCL);-MQ" $(CC) $(PORT_CFLAGS) -I$(DEVKITPRO)/libctru/include -MMD -MP -MQ"$@" -c $< -o $@

$(PAK_READER_OBJ): ../pak/src/pak.c ../pak/include/pak.h
	@mkdir -p $(dir $@)
	@echo "  CC  libpak reader"
	@MSYS2_ARG_CONV_EXCL="$(MSYS2_ARG_CONV_EXCL);-MQ" $(CC) $(CFLAGS) -MMD -MP -MQ"$@" -c $< -o $@

# Compile the ARM7 driver *without* the ARM9 flags used everywhere else.
# The port patches redirect its sound registers and avoid the ARM9 scheduler.
$(OUT)/arm7_raw/%.o: $(SDK)/libraries/%.c $(GEN)/nitro/fx/fx_const.h
	@mkdir -p $(dir $@)
	@echo "  ARM7 CC $(notdir $<)"
	@MSYS2_ARG_CONV_EXCL="$(MSYS2_ARG_CONV_EXCL);-MQ" $(CC) $(CFLAGS) -USDK_ARM9 -DSDK_ARM7 -include nitro/misc.h -include stdint.h -MMD -MP -MQ"$@" -c $< -o $@

# Produce one shared mapping from every ARM7 definition, not a naïve
# --prefix-symbols (which would rename libc/OS references too).
$(ARM7_MAP): $(ARM7_RAW)
	@mkdir -p $(dir $@)
	@$(NM) -g --defined-only $(ARM7_RAW) | awk 'NF == 3 && $$2 ~ /^[TDBRCSG]$$/ { print $$3 " N7_" $$3 }' | sort -u > $@

$(OUT)/arm7_renamed/%.o: $(OUT)/arm7_raw/%.o $(ARM7_MAP)
	@mkdir -p $(dir $@)
	@cp $< $@
	@$(OBJCOPY) --redefine-syms=$(ARM7_MAP) $@

$(LIB): $(SDK_OBJS) $(PORT_OBJS) $(ARM7_OBJS)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo "built $@"

# Pure-C chip tests link no NitroSDK or platform code.
SOUND_CHIP_TEST_BIN := $(OUT)/test_sound_chip
# The private headers port_sound_chip.c is made of.
SOUND_CHIP_PARTS := $(wildcard src/port_sound_*.h)
$(SOUND_CHIP_TEST_BIN): tests/test_sound_chip.c tests/sound_chip_reference.c src/port_sound_chip.c $(SOUND_CHIP_PARTS) include/nitro_port_sound_chip.h
	@mkdir -p $(dir $@)
	$(CC) $(PORT_CFLAGS) $(LDFLAGS) -Iinclude tests/test_sound_chip.c tests/sound_chip_reference.c src/port_sound_chip.c -o $@

# Original ARM9 API to the renamed ARM7 driver through the virtual PXI
# protocol, with a synthetic SSEQ/SBNK/SWAR fixture (no game content).
SOUND_SEQ_TEST_BIN := $(OUT)/test_sound_sequence
$(SOUND_SEQ_TEST_BIN): tests/test_sound_sequence.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# Measurement tool, not a test: plays one sequence of a retail SDAT through the
# port's audio stack (tests/sdat_render.c) and writes a WAV and mixer diagnostics.
# Host32 only, and it needs NitroSystem's archive: SDAT_NNS_LIB=<libnitrosystem.a>.
# `python3 tools/hgss_nitro.py sdat-render --out DIR` builds both archives first.
# sdat_render has the diagnostics (NITRO_SOUND_STATS compiles port_sound_chip.c
# with the frame hook); sdat_render_release has the port's own mixer, for timing.
SDAT_RENDER_BIN := $(OUT)/sdat_render
SDAT_RENDER_RELEASE_BIN := $(OUT)/sdat_render_release
SDAT_NNS_LIB ?=
.PHONY: sdat_render sdat_render_release
sdat_render: $(SDAT_RENDER_BIN)
sdat_render_release: $(SDAT_RENDER_RELEASE_BIN)

# The game's NitroSystem volume table (_0210D750) is the port's own object, which
# tools/hgss_game.py links into the game; the renderers link the same one, or
# NNS_SndMain has no definition for it.
SDAT_VOLUME_TABLE := $(ENGINE)/src/compat/hgss/src/nns_volume_table.c

$(SDAT_RENDER_BIN): tests/sdat_render.c src/port_sound_chip.c $(SOUND_CHIP_PARTS) include/nitro_port_sound_chip.h $(LIB) $(SDAT_NNS_LIB) $(SDAT_VOLUME_TABLE)
	@test "$(TARGET)" = host32 || { echo "sdat_render needs TARGET=host32"; exit 1; }
	@test -n "$(SDAT_NNS_LIB)" || { echo "set SDAT_NNS_LIB=<libnitrosystem.a> (tools/hgss_nitro.py sdat-render does)"; exit 1; }
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(NNS_INCLUDES) -DNITRO_SOUND_STATS $(LDFLAGS) $< src/port_sound_chip.c $(SDAT_VOLUME_TABLE) \
		-Wl,--start-group $(SDAT_NNS_LIB) $(LIB) -Wl,--end-group -lm -o $@

$(SDAT_RENDER_RELEASE_BIN): tests/sdat_render.c $(LIB) $(SDAT_NNS_LIB) $(SDAT_VOLUME_TABLE)
	@test "$(TARGET)" = host32 || { echo "sdat_render_release needs TARGET=host32"; exit 1; }
	@test -n "$(SDAT_NNS_LIB)" || { echo "set SDAT_NNS_LIB=<libnitrosystem.a> (tools/hgss_nitro.py sdat-render does)"; exit 1; }
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(NNS_INCLUDES) $(LDFLAGS) $< $(SDAT_VOLUME_TABLE) \
		-Wl,--start-group $(SDAT_NNS_LIB) $(LIB) -Wl,--end-group -lm -o $@

# Unit tests run on the PC only.
TEST_BIN := $(OUT)/test_nitro

$(TEST_BIN): tests/test_nitro.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# An independent FS_* integration test uses only synthetic bytes produced by
# the project's real Python pack writer (no ROM contents are checked in).
FS_TEST_BIN := $(OUT)/test_fs_pak
FS_FIXTURE_DIR := $(OUT)/fs_fixture
FS_FIXTURE_STAMP := $(FS_FIXTURE_DIR)/.generated

$(FS_TEST_BIN): tests/test_fs_pak.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

$(FS_FIXTURE_STAMP): tests/make_fs_fixture.py ../../builder/pack.py
	@mkdir -p $(FS_FIXTURE_DIR)
	python3 tests/make_fs_fixture.py $(FS_FIXTURE_DIR)
	@touch $@

# Threads, interrupts with threads, timers: a program of their own, since
# once the SDK's threads start the program's thread is theirs for good.
THREAD_TEST_BIN := $(OUT)/test_threads

$(THREAD_TEST_BIN): tests/test_threads.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# Call the actual ARM9 CARD/RTC/PM/TP APIs against virtual ARM7 handlers.
# The integration executable creates its own temporary .sav and removes it.
ARM7_TEST_BIN := $(OUT)/test_arm7

$(ARM7_TEST_BIN): tests/test_arm7.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# The software 2D renderer, set up through the SDK's own display functions.
RENDER_TEST_BIN := $(OUT)/test_render

$(RENDER_TEST_BIN): tests/test_render.c tests/render2d_reference.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< tests/render2d_reference.c $(LIB) -lm -o $@

# DS geometry command decoder + software PC triangle raster reference.
# Tests use invented geometry and texture bytes, never the ROM or data pack.
GX3D_TEST_BIN := $(OUT)/test_gx3d
# Compile the *patched original* NitroSystem gecom.c into this synthetic
# test, so a real reg_G3X_GXFIFO store (not our decoder API) is exercised.
$(GX3D_TEST_BIN): tests/test_gx3d.c $(NNS)/libraries/g3d/src/gecom.c $(LIB)
	$(CC) $(CFLAGS) $(NNS_INCLUDES) $(LDFLAGS) tests/test_gx3d.c $(NNS)/libraries/g3d/src/gecom.c $(LIB) -lm -pthread -o $@

# NitroSystem's VRAM transfer manager (the *patched original*) with the
# port's OS_Halt: the 3D transfers done when the frame ends.
VRAM_TRANSFER_TEST_BIN := $(OUT)/test_vram_transfer
$(VRAM_TRANSFER_TEST_BIN): tests/test_vram_transfer.c $(NNS)/libraries/gfd/src/VramTransferMan/gfd_VramTransferManager.c $(LIB)
	$(CC) $(CFLAGS) $(NNS_INCLUDES) $(LDFLAGS) tests/test_vram_transfer.c $(NNS)/libraries/gfd/src/VramTransferMan/gfd_VramTransferManager.c $(LIB) -lm -o $@

# Race-test the three-slot scene handoff and the pure-C vertex builder.
GX3D_PLUMBING_TEST_BIN := $(OUT)/test_gx3d_plumbing
$(GX3D_PLUMBING_TEST_BIN): tests/test_gx3d_plumbing.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# The lower screen as a menu: its drawing and its touches (port_lowermenu.c).
LOWERMENU_TEST_BIN := $(OUT)/test_lowermenu
$(LOWERMENU_TEST_BIN): tests/test_lowermenu.c $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -o $@

# The port's own settings (port_options.c): plain C, no SDK.
OPTIONS_TEST_BIN := $(OUT)/test_options
$(OPTIONS_TEST_BIN): tests/test_options.c src/port_options.c include/nitro_port_options.h
	@mkdir -p $(dir $@)
	$(CC) $(PORT_CFLAGS) $(LDFLAGS) -Iinclude tests/test_options.c src/port_options.c -o $@

# The pixel-art upscaler and texture tiler: plain C, no SDK.
UPSCALE_TEST_BIN := $(OUT)/test_upscale
$(UPSCALE_TEST_BIN): tests/test_upscale.c src/port_upscale.c include/nitro_port_upscale.h
	@mkdir -p $(dir $@)
	$(CC) $(PORT_CFLAGS) $(LDFLAGS) -Iinclude tests/test_upscale.c src/port_upscale.c -o $@

# xBRZ at 2x (the 3D's textures, filter3d xbrz): plain C, no SDK. SSE for
# the doubles on a 32-bit PC, as the 3DS's VFP and a 64-bit PC do them (the
# x87's wider ones could decide an edge's way otherwise, and the hashes of
# the original xBRZ's output wouldn't match).
XBRZ_TEST_BIN := $(OUT)/test_xbrz
$(XBRZ_TEST_BIN): tests/test_xbrz.c src/port_xbrz.c include/nitro_port_xbrz.h
	@mkdir -p $(dir $@)
	$(CC) $(PORT_CFLAGS) $(if $(filter host32,$(TARGET)),-msse2 -mfpmath=sse) $(LDFLAGS) -Iinclude tests/test_xbrz.c src/port_xbrz.c -lm -o $@

# Sun shadows' setup (port_shadow.c): plain C, no SDK.
SHADOW_TEST_BIN := $(OUT)/test_shadow
$(SHADOW_TEST_BIN): tests/test_shadow.c src/port_shadow.c include/nitro_port_shadow.h
	@mkdir -p $(dir $@)
	$(CC) $(PORT_CFLAGS) $(LDFLAGS) -Iinclude tests/test_shadow.c src/port_shadow.c -lm -o $@

# Same scenes with and without the geometry thread, for a recording of the
# game (the PC runner's --gx-record FILE): make replay, then
# build/host/gx3d_replay FILE. Not run by `make test`.
GX3D_REPLAY_BIN := $(OUT)/gx3d_replay
$(GX3D_REPLAY_BIN): tests/gx3d_replay.c $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(LIB) -lm -pthread -o $@
replay: $(GX3D_REPLAY_BIN)

test: $(TEST_BIN) $(FS_TEST_BIN) $(FS_FIXTURE_STAMP) $(THREAD_TEST_BIN) $(ARM7_TEST_BIN) $(SOUND_CHIP_TEST_BIN) $(SOUND_SEQ_TEST_BIN) $(RENDER_TEST_BIN) $(GX3D_TEST_BIN) $(GX3D_PLUMBING_TEST_BIN) $(VRAM_TRANSFER_TEST_BIN) $(UPSCALE_TEST_BIN) $(XBRZ_TEST_BIN) $(SHADOW_TEST_BIN) $(LOWERMENU_TEST_BIN) $(OPTIONS_TEST_BIN)
	./$(TEST_BIN)
	./$(FS_TEST_BIN) $(FS_FIXTURE_DIR)
	./$(THREAD_TEST_BIN)
	./$(ARM7_TEST_BIN)
	./$(SOUND_CHIP_TEST_BIN)
	./$(SOUND_SEQ_TEST_BIN)
	./$(RENDER_TEST_BIN)
	./$(GX3D_TEST_BIN)
	./$(GX3D_PLUMBING_TEST_BIN)
	./$(VRAM_TRANSFER_TEST_BIN)
	./$(UPSCALE_TEST_BIN)
	./$(LOWERMENU_TEST_BIN)
	cd $(OUT) && ./test_options
	./$(XBRZ_TEST_BIN)
	./$(SHADOW_TEST_BIN)

clean:
	rm -rf build

# Only compiler-produced objects have .d files; renamed ARM7 objects depend on
# their raw object and symbol map. Normalize native GCC targets to Make paths.
DEP_OBJECTS := $(SDK_OBJS) $(PORT_OBJS) $(ARM7_RAW)
DEP_FILES := $(DEP_OBJECTS:.o=.d)
DEP_STAMP := $(OUT)/.header-deps-v1
$(DEP_STAMP): $(firstword $(MAKEFILE_LIST)) $(ENGINE)/src/compat/common.mk
	@mkdir -p $(dir $@)
	@touch $@
$(DEP_OBJECTS): $(DEP_STAMP)
.PHONY: missing-dependency-file
missing-dependency-file:
$(patsubst %.d,%.o,$(filter-out $(wildcard $(DEP_FILES)),$(DEP_FILES))): missing-dependency-file
-include $(wildcard $(DEP_FILES))
