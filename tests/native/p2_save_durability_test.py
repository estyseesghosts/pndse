#!/usr/bin/env python3
"""Fault-injection host tests for the two-generation save store.

Compiles the production port_card.c, port_save_import.c and port_save_backup.c
with small NitroSDK/libctru stubs and exercises torn writes, killed flushes,
wrong-game images, a full SD, corrupt-live-file recovery, auto-backup retries
and the HOME gate. Also compiles fix-disabled mutants and asserts each of the
four required fault tests fails without its fix (A3#12).

Run from the repository root: python3 tests/native/p2_save_durability_test.py
"""

import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SAVE_BYTES = 512 * 1024

NITRO_H = """
#ifndef NITRO_H_
#define NITRO_H_
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
typedef enum {
    CARD_REQ_INIT = 0,
    CARD_REQ_ACK = 1,
    CARD_REQ_IDENTIFY = 2,
    CARD_REQ_READ_BACKUP = 3,
    CARD_REQ_WRITE_BACKUP = 4,
    CARD_REQ_PROGRAM_BACKUP = 5,
    CARD_REQ_VERIFY_BACKUP = 6,
    CARD_REQ_ERASE_PAGE_BACKUP = 7,
    CARD_REQ_ERASE_SECTOR_BACKUP = 8,
    CARD_REQ_ERASE_CHIP_BACKUP = 12,
    CARD_REQ_READ_STATUS = 13,
    CARD_REQ_WRITE_STATUS = 14,
    CARD_REQ_ERASE_SUBSECTOR_BACKUP = 15
} CARDRequest;
typedef enum {
    CARD_RESULT_SUCCESS = 0,
    CARD_RESULT_FAILURE = 1,
    CARD_RESULT_UNSUPPORTED = 2,
    CARD_RESULT_NO_RESPONSE = 3
} CARDResult;
#define CARD_BACKUP_TYPE_FLASH_4MBITS 3
#define PXI_FIFO_TAG_FS 4
typedef struct CARDiCommandArg {
    u32 type;
    u32 src;
    u32 dst;
    u32 len;
    CARDResult result;
} CARDiCommandArg;
typedef struct {
    CARDiCommandArg *cmd;
    u32 len;
    u32 dst;
} CardCommon;
extern CardCommon cardi_common;
#endif
"""

NITRO_PORT_H = """
#ifndef NITRO_PORT_H_
#define NITRO_PORT_H_
#include <nitro.h>
void NitroPort_Log(const char *format, ...);
void NitroPort_Arm7Reply(int tag, u32 data, BOOL err);
BOOL NitroPort_SetSavePath(const char *path);
#endif
"""

CARD_COMMON_H = """
#ifndef HGSS_COMPAT_CARD_COMMON_H
#define HGSS_COMPAT_CARD_COMMON_H
#define CARD_REQ_READ_STATUS 13
#define CARD_REQ_WRITE_STATUS 14
#define CARD_REQ_ERASE_SUBSECTOR_BACKUP 15
#endif
"""

TEST_C = r"""
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <nitro.h>
#include "port_platform.h"
#include <nitro_port_cheats.h>
#include <nitro_port_menu.h>

void NitroPort_HandleCard(int tag, u32 data, BOOL err);
BOOL NitroPort_SetSavePath(const char *path);
void NitroPort_CardFlush(void);
int NitroPort_BackupMake(void);
int NitroPort_BackupCount(void);
int NitroPort_BackupIsAutomatic(int index);
void PortCard_Lock(void);
void PortCard_Unlock(void);

#define SAVE_BYTES (512u * 1024u)
#define PAYLOAD_BYTES 0xf618u
#define SECTOR_BYTES (256u * 1024u)
#define MAGIC 0x20060623u

CardCommon cardi_common;
/* CARDiCommandArg carries 32-bit addresses, so all command buffers live in
 * static storage (< 4 GiB on the host), never on the 64-bit stack. */
static unsigned char s_card_buf[SAVE_BYTES];
static unsigned char s_last_byte;
static int s_backups_on;
static time_t s_now = 1766516400;
static int s_home_allowed = 1;
static int s_home_disabled, s_home_enabled;

bool aptSetHomeAllowed(bool allowed) {
    if (allowed) {
        ++s_home_enabled;
    } else {
        ++s_home_disabled;
    }
    s_home_allowed = allowed ? 1 : 0;
    return allowed;
}

int NitroPort_Cheat(NitroPortCheat cheat) {
    return cheat == NITRO_PORT_CHEAT_SAVE_BACKUPS && s_backups_on;
}

time_t time(time_t *out) {
    if (out != NULL) {
        *out = s_now;
    }
    return s_now;
}

uint64_t NitroPortPlatform_Nanoseconds(void) {
    return 0;
}

void NitroPortPlatform_Sleep(uint32_t microseconds) {
    usleep(microseconds ? microseconds : 1);
}

void NitroPort_Log(const char *format, ...) {
    va_list ap;
    (void)format;
    va_start(ap, format);
    va_end(ap);
}

void NitroPort_Arm7Reply(int tag, u32 data, BOOL err) {
    (void)tag;
    (void)data;
    (void)err;
}

static uint16_t crc16(const unsigned char *data, size_t size) {
    uint16_t crc = 0xffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void put_le32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static void put_le16(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void make_valid_image(unsigned char *image, unsigned char seed) {
    memset(image, 0xff, SAVE_BYTES);
    image[0] = seed;
    for (int sector = 0; sector < 2; ++sector) {
        unsigned char *base = image + sector * SECTOR_BYTES;
        unsigned char *footer = base + PAYLOAD_BYTES;
        put_le32(footer, 1u);
        put_le32(footer + 4, 0xf628u);
        put_le32(footer + 8, MAGIC);
        put_le16(footer + 12, 0u);
        put_le16(footer + 14, crc16(base, PAYLOAD_BYTES));
    }
}

static void write_file(const char *path, const unsigned char *bytes, size_t size) {
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(bytes, 1, size, file) == size);
    assert(fclose(file) == 0);
}

static long file_size(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static unsigned char *read_file(const char *path, size_t size) {
    unsigned char *bytes = malloc(size);
    FILE *file = fopen(path, "rb");
    assert(bytes != NULL && file != NULL);
    assert(fread(bytes, 1, size, file) == size);
    assert(fclose(file) == 0);
    return bytes;
}

/* CARDiCommandArg is a fixed ARM9-owned block in the real SDK. */
static CARDiCommandArg s_cmd;

static CARDResult card_command(CARDRequest req, CARDiCommandArg *cmd) {
    cardi_common.cmd = cmd;
    NitroPort_HandleCard(PXI_FIFO_TAG_FS, req, TRUE);
    return cmd->result;
}

static CARDResult identify(void) {
    s_cmd = (CARDiCommandArg){.type = CARD_BACKUP_TYPE_FLASH_4MBITS};
    return card_command(CARD_REQ_IDENTIFY, &s_cmd);
}

static CARDResult read_byte(u32 offset) {
    s_cmd = (CARDiCommandArg){.type = CARD_BACKUP_TYPE_FLASH_4MBITS, .src = offset,
                              .dst = (u32)(uintptr_t)s_card_buf, .len = 1};
    const CARDResult result = card_command(CARD_REQ_READ_BACKUP, &s_cmd);
    if (result == CARD_RESULT_SUCCESS) {
        s_last_byte = s_card_buf[0];
    }
    return result;
}

static CARDResult erase_at(u32 offset) {
    s_cmd = (CARDiCommandArg){.type = CARD_BACKUP_TYPE_FLASH_4MBITS, .dst = offset, .len = 256};
    return card_command(CARD_REQ_ERASE_SUBSECTOR_BACKUP, &s_cmd);
}

/* One page of a longer stream write: pending until the next request or flush. */
static CARDResult stage_pending(u32 offset, unsigned char value) {
    s_card_buf[0] = value;
    s_cmd = (CARDiCommandArg){.type = CARD_BACKUP_TYPE_FLASH_4MBITS, .dst = offset,
                              .src = (u32)(uintptr_t)s_card_buf, .len = 1};
    cardi_common.len = 2;
    cardi_common.dst = offset;
    return card_command(CARD_REQ_WRITE_BACKUP, &s_cmd);
}

static char *join(const char *dir, const char *leaf) {
    size_t n = strlen(dir) + strlen(leaf) + 2;
    char *out = malloc(n);
    assert(out != NULL);
    snprintf(out, n, "%s/%s", dir, leaf);
    return out;
}

static void reopen(const char *path) {
    assert(NitroPort_SetSavePath(NULL) == TRUE);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
}

static void torn_write(const char *dir) {
    char *path = join(dir, "torn.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0x11);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
    assert(read_byte(0) == CARD_RESULT_SUCCESS && s_last_byte == 0x11);
    assert(erase_at(0) == CARD_RESULT_SUCCESS);
    assert(stage_pending(16, 0x22) == CARD_RESULT_SUCCESS);
    assert(erase_at(32) == CARD_RESULT_SUCCESS); /* commits the pending page */
    assert(read_byte(16) == CARD_RESULT_SUCCESS && s_last_byte == 0x22);

    setenv("PORT_CARD_TEST_FAULT", "torn_write", 1);
    const CARDResult torn = erase_at(4096);
    unsetenv("PORT_CARD_TEST_FAULT");
    assert(torn == CARD_RESULT_FAILURE);
    /* The raw image is untouched and still a full valid generation. */
    assert(file_size(path) == (long)SAVE_BYTES);
    unsigned char *after = read_file(path, SAVE_BYTES);
    assert(after[0] == 0xff && after[16] == 0x22 && after[4096] == 0xff);
    free(after);

    /* A later write repairs the damaged slot and keeps the intact one. */
    assert(erase_at(8192) == CARD_RESULT_SUCCESS);
    reopen(path);
    assert(read_byte(0) == CARD_RESULT_SUCCESS && s_last_byte == 0xff);
    assert(read_byte(16) == CARD_RESULT_SUCCESS && s_last_byte == 0x22);
    assert(read_byte(8192) == CARD_RESULT_SUCCESS && s_last_byte == 0xff);
    printf("PASS torn_write: a torn generation leaves the previous one intact\n");
    free(path);
    free(image);
}

static void killed_flush(const char *dir) {
    char *path = join(dir, "flush.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0x33);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);

    assert(stage_pending(16, 0x44) == CARD_RESULT_SUCCESS);
    setenv("PORT_CARD_TEST_FAULT", "killed_flush", 1);
    NitroPort_CardFlush();
    unsetenv("PORT_CARD_TEST_FAULT");
    reopen(path);
    assert(read_byte(16) == CARD_RESULT_SUCCESS && s_last_byte == 0xff);

    assert(stage_pending(16, 0x44) == CARD_RESULT_SUCCESS);
    NitroPort_CardFlush();
    reopen(path);
    assert(read_byte(16) == CARD_RESULT_SUCCESS && s_last_byte == 0x44);
    printf("PASS killed_flush: fsync failure is not reported as durable\n");
    free(path);
    free(image);
}

struct hold_arg {
    int acquired;
};

static void *hold_lock(void *arg) {
    struct hold_arg *hold = arg;
    PortCard_Lock();
    hold->acquired = 1;
    usleep(350000); /* longer than the old 200 ms CardFlush timeout */
    PortCard_Unlock();
    return NULL;
}

static void flush_wait(const char *dir) {
    char *path = join(dir, "wait.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    pthread_t thread;
    struct hold_arg hold = {0};
    assert(image != NULL);
    make_valid_image(image, 0x55);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
    assert(stage_pending(16, 0x66) == CARD_RESULT_SUCCESS);

    assert(pthread_create(&thread, NULL, hold_lock, &hold) == 0);
    while (!hold.acquired) {
        usleep(1000);
    }
    NitroPort_CardFlush();
    assert(pthread_join(thread, NULL) == 0);
    reopen(path);
    assert(read_byte(16) == CARD_RESULT_SUCCESS && s_last_byte == 0x66);
    printf("PASS flush_wait: CardFlush waits out an active card request\n");
    free(path);
    free(image);
}

static void wrong_game(const char *dir) {
    char *path = join(dir, "wrong.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    unsigned char *back;
    assert(image != NULL);
    memset(image, 0xa5, SAVE_BYTES); /* 512 KiB, with no HGSS footer */
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_UNSUPPORTED);
    assert(read_byte(0) == CARD_RESULT_UNSUPPORTED);
    back = read_file(path, SAVE_BYTES);
    assert(memcmp(back, image, SAVE_BYTES) == 0); /* not clobbered */
    free(back);
    printf("PASS wrong_game: rejected with the game's documented failure value\n");
    free(path);
    free(image);
}

static void full_sd(const char *dir) {
    char *path = join(dir, "full.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0x77);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
    assert(erase_at(0) == CARD_RESULT_SUCCESS);

    setenv("PORT_CARD_TEST_FAULT", "full_sd", 1);
    const CARDResult failed = erase_at(4096);
    unsetenv("PORT_CARD_TEST_FAULT");
    assert(failed == CARD_RESULT_FAILURE);
    reopen(path);
    assert(identify() == CARD_RESULT_SUCCESS);
    assert(read_byte(0) == CARD_RESULT_SUCCESS && s_last_byte == 0xff);
    assert(read_byte(4096) == CARD_RESULT_SUCCESS && s_last_byte == 0xff);
    assert(file_size(path) == (long)SAVE_BYTES);
    printf("PASS full_sd: failure propagates and the previous generation survives\n");
    free(path);
    free(image);
}

static void blank_creation(const char *dir) {
    char *path = join(dir, "fresh.sav");
    /* A full SD during first-launch blank creation must not leave a short
     * .sav that fails every subsequent boot. */
    setenv("PORT_CARD_TEST_FAULT", "torn_blank", 1);
    assert(NitroPort_SetSavePath(path) == FALSE);
    unsetenv("PORT_CARD_TEST_FAULT");
    assert(file_size(path) == -1);

    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(file_size(path) == (long)SAVE_BYTES);
    assert(identify() == CARD_RESULT_SUCCESS);
    printf("PASS blank_creation: a failed blank save leaves nothing behind\n");
    free(path);
}

static void corrupt_recovery(const char *dir) {
    char *path = join(dir, "corrupt.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0x88);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(NitroPort_BackupMake() == TRUE);
    assert(NitroPort_BackupCount() == 1);

    /* A torn live file: recovery must consult backups, not only missing files. */
    write_file(path, image, 100);
    reopen(path);
    assert(read_byte(0) == CARD_RESULT_SUCCESS && s_last_byte == 0x88);
    assert(file_size(path) == (long)SAVE_BYTES);
    printf("PASS corrupt_recovery: a short live file was restored from backups\n");
    free(path);
    free(image);
}

static void auto_backup_retry(const char *dir) {
    char *path = join(dir, "retry.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0x99);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
    s_backups_on = 1;

    setenv("PORT_CARD_TEST_FAULT", "full_sd", 1);
    assert(erase_at(0) == CARD_RESULT_FAILURE);
    unsetenv("PORT_CARD_TEST_FAULT");
    assert(NitroPort_BackupCount() == 0);

    /* Restore a non-blank save with automatic backups off, then let the
     * retry window open. */
    s_backups_on = 0;
    assert(stage_pending(32, 0x42) == CARD_RESULT_SUCCESS);
    assert(erase_at(4096) == CARD_RESULT_SUCCESS);
    s_backups_on = 1;
    s_now += 60;
    assert(erase_at(8192) == CARD_RESULT_SUCCESS);
    assert(NitroPort_BackupCount() == 1);
    assert(NitroPort_BackupIsAutomatic(0) == 1);
    printf("PASS auto_backup_retry: backup retries later in the session\n");
    free(path);
    free(image);
}

static unsigned opens;
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode) {
    ++opens;
    return __real_fopen(path, mode);
}

static void home_gate(const char *dir) {
    char *path = join(dir, "home.sav");
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 0xaa);
    write_file(path, image, SAVE_BYTES);
    assert(NitroPort_SetSavePath(path) == TRUE);
    assert(identify() == CARD_RESULT_SUCCESS);
    opens = 0;
    for (u32 i = 0; i < 1120; ++i) {
        assert(read_byte(i * 256) == CARD_RESULT_SUCCESS);
    }
    assert(opens == 0);
    s_home_disabled = s_home_enabled = 0;
    assert(erase_at(0) == CARD_RESULT_SUCCESS);
    assert(s_home_disabled > 0 && s_home_enabled == s_home_disabled);
    assert(s_home_allowed == 1);
    printf("PASS home_gate: HOME is blocked and restored around a card request\n");
    free(path);
    free(image);
}

extern BOOL PortCard_ImageValid(const unsigned char *image);

static void platinum(void) {
    unsigned char *image = malloc(SAVE_BYTES);
    assert(image != NULL);
    make_valid_image(image, 1);
    assert(!PortCard_ImageValid(image));
    memset(image, 0xff, SAVE_BYTES);
    unsigned char *base = image + SECTOR_BYTES;
    unsigned char *footer = base + 0xcf18u;
    put_le32(footer + 8, 0xcf2cu);
    put_le32(footer + 12, MAGIC);
    footer[16] = 0;
    put_le16(footer + 18, crc16(base, 0xcf18u));
    assert(PortCard_ImageValid(image));
    base[0] ^= 1;
    assert(!PortCard_ImageValid(image));
    free(image);
    puts("PASS Platinum backup sector, wrong game and bad CRC");
}

int main(int argc, char **argv) {
    assert(argc == 3);
    if (strcmp(argv[2], "platinum") == 0) {
        platinum();
    } else if (strcmp(argv[2], "torn_write") == 0) {
        torn_write(argv[1]);
    } else if (strcmp(argv[2], "killed_flush") == 0) {
        killed_flush(argv[1]);
    } else if (strcmp(argv[2], "flush_wait") == 0) {
        flush_wait(argv[1]);
    } else if (strcmp(argv[2], "wrong_game") == 0) {
        wrong_game(argv[1]);
    } else if (strcmp(argv[2], "full_sd") == 0) {
        full_sd(argv[1]);
    } else if (strcmp(argv[2], "blank_creation") == 0) {
        blank_creation(argv[1]);
    } else if (strcmp(argv[2], "corrupt_recovery") == 0) {
        corrupt_recovery(argv[1]);
    } else if (strcmp(argv[2], "auto_backup_retry") == 0) {
        auto_backup_retry(argv[1]);
    } else if (strcmp(argv[2], "home_gate") == 0) {
        home_gate(argv[1]);
    } else {
        fprintf(stderr, "unknown scenario %s\n", argv[2]);
        return 2;
    }
    return 0;
}
"""

SCENARIOS = ("torn_write", "killed_flush", "flush_wait", "wrong_game", "full_sd",
             "blank_creation", "corrupt_recovery", "auto_backup_retry", "home_gate")

# (source file, marker, replacement, scenario). Every scenario demonstrably
# fails with its fix removed (A3#12).
MUTANTS = {
    # Write the torn generation straight into the live raw image: a single
    # point of failure, as in the interim backend.
    "torn_write": (
        "card",
        'ok = write_durable_parts(gen_path, header, sizeof(header), sImage, SAVE_BYTES, "gen");',
        'ok = write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "gen");',
    ),
    # Ignore the killed fsync result.
    "killed_flush": (
        "card",
        '    if (card_fault_is("killed_flush")) {\n'
        '        errno = EIO; /* fsync killed before the data reached the card */\n'
        '        ok = FALSE;\n'
        '    } else if (fsync(fileno(file)) != 0) {',
        '    if (fsync(fileno(file)) != 0) {',
    ),
    # Accept a full SD as success.
    "full_sd": (
        "card",
        '    if (card_fault_is("full_sd")) {\n'
        '        errno = ENOSPC;\n'
        '        return FALSE;\n'
        '    }',
        '    /* full sd ignored */',
    ),
    # Accept a wrong-game image without identity/checksum validation.
    "wrong_game": (
        "card",
        '    if (sIdentityBad && (request == CARD_REQ_IDENTIFY || request == CARD_REQ_READ_BACKUP)) {',
        '    if (0 && sIdentityBad) {',
    ),
    # Leave the short blank .sav behind after a failed first-launch creation.
    "blank_creation": (
        "card",
        '            (void)unlink(sSavePath);\n            return FALSE;',
        '            return FALSE;',
    ),
    # Recovery only on a missing file, never on a corrupt one.
    "corrupt_recovery": (
        "card",
        '} else if (PortSaveBackup_Recover(sImage)) {',
        '} else if (FALSE) {',
    ),
    # Disable automatic backups for the session on first failure.
    "auto_backup_retry": (
        "backup",
        '        s_auto_retry_after = now + AUTO_RETRY_SECONDS;',
        '        s_auto_done = TRUE;',
    ),
    # Leave HOME enabled around a card request.
    "home_gate": (
        "card",
        '    aptSetHomeAllowed(false);\n    lock();',
        '    (void)0;\n    lock();',
    ),
}

# A marker matches its code with any whitespace between the tokens, so a bulk
# format pass cannot rewrap a marker out of reach of the harness.
MUTANT_PATTERN = {
    name: re.compile(r"\s+".join(re.escape(part) for part in old.split()))
    for name, (which, old, new) in MUTANTS.items()
}


def build(tmp, sources, name, *, wrap_open=False):
    includes = [tmp, ROOT / "src/compat/nitro/src"]
    exe = tmp / name
    # The card and save-image buffers are addressed as 32-bit values, as on
    # the console. A PIE-by-default compiler (Debian's gcc) puts them above
    # 4 GiB and the truncated addresses fault; test_sound_gain.py does the same.
    args = ["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-DPORT_CARD_TEST", "-pthread", "-fno-pie", "-no-pie"]
    if wrap_open:
        args.append("-Wl,--wrap=fopen")
    if name == "platinum.exe":
        args.append("-DKJ_SAVE_PLATINUM")
    for include in includes:
        args += ["-I", include.as_posix()]
    args += ["-idirafter", (ROOT / "src/compat/nitro/include").as_posix()]
    args += [str(source) for source in sources]
    args += ["-o", exe.as_posix()]
    subprocess.run(args, cwd=ROOT, check=True)
    return exe


def run_scenario(exe, scenario, data_dir):
    env = dict(os.environ)
    env.pop("PORT_CARD_TEST_FAULT", None)
    return subprocess.run([exe.as_posix(), data_dir.as_posix(), scenario],
                          cwd=ROOT, env=env, text=True, capture_output=True)


def audit_durability_calls():
    """A3#6: every fsync/fclose/fflush in the save path must be checked."""
    for name in ("port_card.c", "port_save_backup.c", "port_save_import.c"):
        path = ROOT / "src/compat/nitro/src" / name
        for number, line in enumerate(path.read_text().splitlines(), 1):
            stripped = line.strip()
            if stripped.startswith("/*") or stripped.startswith("*"):
                continue
            if ("fsync(" in stripped or "fclose(" in stripped or "fflush(" in stripped):
                if stripped.startswith("(void)") or ("!= 0" not in stripped and
                                                     "== 0" not in stripped):
                    raise SystemExit(f"FAIL unchecked durability call: {name}:{number}: "
                                     f"{stripped}")
    print("PASS durability audit: every fsync/fclose/fflush is checked", flush=True)


def main():
    audit_durability_calls()
    with tempfile.TemporaryDirectory(prefix="pndse-p2-durability-") as tmp:
        tmp = Path(tmp)
        (tmp / "nitro.h").write_text(NITRO_H)
        (tmp / "nitro_port.h").write_text(NITRO_PORT_H)
        (tmp / "card_common.h").write_text(CARD_COMMON_H)
        (tmp / "test.c").write_text(TEST_C)

        card = ROOT / "src/compat/nitro/src/port_card.c"
        backup = ROOT / "src/compat/nitro/src/port_save_backup.c"
        importer = ROOT / "src/compat/nitro/src/port_save_import.c"

        sources = [card, importer, backup, tmp / "test.c"]
        plat = build(tmp, sources, "platinum.exe", wrap_open=True)
        subprocess.run([plat, tmp, "platinum"], check=True)
        exe = build(tmp, sources, "p2_driver.exe", wrap_open=True)
        with tempfile.TemporaryDirectory(prefix="pndse-p2-data-") as data:
            data = Path(data)
            for scenario in SCENARIOS:
                result = run_scenario(exe, scenario, data)
                if result.returncode != 0:
                    raise SystemExit(f"FAIL {scenario} (rc={result.returncode})\n"
                                     f"{result.stdout}{result.stderr}")
                print(result.stdout.strip(), flush=True)

        # A3#12: every fault-injection test must fail with its fix removed.
        for scenario, (which, old, new) in MUTANTS.items():
            origin = card if which == "card" else backup
            source = origin.read_text()
            located = MUTANT_PATTERN[scenario].search(source)
            if located is None:
                raise SystemExit(f"mutant marker missing for {scenario}")
            source = source[:located.start()] + new + source[located.end():]
            mutated = tmp / f"mutant_{scenario}.c"
            mutated.write_text(source)
            sources = ([mutated, importer, backup] if which == "card"
                       else [card, importer, mutated])
            mutant_exe = build(tmp, [*sources, tmp / "test.c"],
                               f"p2_mutant_{scenario}.exe", wrap_open=True)
            with tempfile.TemporaryDirectory(prefix="pndse-p2-mut-") as data:
                result = run_scenario(mutant_exe, scenario, Path(data))
                if result.returncode == 0:
                    raise SystemExit(f"FAIL mutant {scenario} still passed without its fix")
            print(f"PASS mutant {scenario}: fails without its fix", flush=True)
    print("PASS p2 save durability: all cases", flush=True)


if __name__ == "__main__":
    main()