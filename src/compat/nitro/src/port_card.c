/*
 * ARM7 CARD backup SPI service over the original NitroSDK PXI protocol.
 * 4 Mbit (512 KiB) FLASH is persisted as a two-generation SaveStore in the
 * port's save folder: the raw .sav image (the exact bytes the game sees, and
 * the format backups and emulator imports use) plus two checksummed generation
 * containers, <path>.gen0 and <path>.gen1. Each commit writes the container
 * that does NOT hold the newest valid generation, then refreshes the raw
 * mirror. A torn write leaves the other generation intact.
 *
 * The ARM9 SDK owns CARDiCommandArg and handles locks, paging, verification
 * and callbacks; we implement the ARM7's shared-memory command execution and
 * ACK. No format change is made to the 512 KiB image the games validate.
 *
 * Durability citations: coffeepot/ctr/engineering/filesystem-and-saves.md
 * (two fixed slots, checked fflush/fsync/fclose, rename is not crash-safe) and
 * coffeepot/ctr/engineering/application-lifecycle.md (aptSetHomeAllowed).
 */
#include <nitro.h>
#include <nitro_port.h>
#include "card_common.h"
#include "port_platform.h"
#include "port_save_backup.h"
#include "port_save_import.h"

/* Declared in port_save_backup.c; the shared header needs no image type. */
extern BOOL PortSaveBackup_Recover(unsigned char *image);

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVE_BYTES (512u * 1024u)
#define ERASE_SECTOR_BYTES (64u * 1024u)
#define ERASE_SUBSECTOR_BYTES 4096u
#define ERASE_PAGE_BYTES 256u

/* HGSS's own SaveChunkFooter, from upstream/include/save.h and save.c:
 * count, size, magic 0x20060623, slot and CRC-16 CCITT (non-reflected).
 * Two 256 KiB sectors, each 0xf618 bytes of data plus a 16-byte footer. */
#define SAVE_CHUNK_MAGIC 0x20060623u
#ifdef KJ_SAVE_PLATINUM
/* Platinum SaveBlockFooter_Validate (savedata.c). NORMAL has two
 * counters, a one-byte block ID and one padding byte. The last 16
 * bytes share the HGSS field offsets, but neither counter enters CRC. */
#define SAVE_CHUNK_PAYLOAD_BYTES 0xcf18u
#define SAVE_CHUNK_SIZE_FIELD 0xcf2cu
#define SAVE_SLOT_OK(footer) ((footer)[12] == 0u)
#else
#define SAVE_CHUNK_PAYLOAD_BYTES 0xf618u
#define SAVE_CHUNK_SIZE_FIELD 0xf628u
#define SAVE_SLOT_OK(footer) (read_le16((footer) + 12) == 0u)
#endif
#define SAVE_SECTOR_BYTES (256u * 1024u)

/* Generation container: explicit little-endian fields, no struct punning. */
#define GEN_MAGIC 0x56534a4bu /* "KJSV" */
#define GEN_VERSION 1u
#define GEN_HEADER_BYTES 24u

static char *sSavePath;
static CARDiCommandArg *sCommand;
static BOOL sAwaitInitAddress;

/* The save's lock: a card request, or NitroPort_CardFlush from the HOME
 * menu's or closing's thread. */
static volatile char sLock;

/* The save, as it is in the file, kept in memory: read once (one request
 * to the SD card), reads served from here, and each change written to the
 * file before the request that ends it completes. (Read and written in
 * pieces of 256 bytes through stdio's 1 KB buffer, loading a save at
 * Continue was some 2000 requests to the card, 1.8 s, and saving 1.7 s;
 * 2026-10-15.)
 *
 * The SDK writes a save 256 bytes (a page) a request: the pages of one
 * write (CARD_WriteAndVerifyFlash...: the game's block of the save, then
 * each footer) go into the store together, with its last page: what the
 * game waits for is the whole write in the file, as before. A write cut
 * short (the 3DS turned off) leaves the other generation whole, as a
 * write cut short on the DS's flash would. */
static unsigned char sImage[SAVE_BYTES];
static u32 sPendingLo = SAVE_BYTES, sPendingHi; /* changed, not in the file yet */
static u32 sFileWrites;
static int sActiveSlot = -1;  /* -1: raw file is newest, 0/1: generation slot */
static u32 sGeneration;       /* generation in the newest valid copy */
static BOOL sLoaded;
static BOOL sIdentityBad;     /* a full-size image that is not this game's save */

/* libctru's declaration, which cannot be included beside NitroSDK's headers.
 * Weak so host test binaries that do not stub it still link; the 3DS build
 * resolves it to libctru's strong definition. */
extern bool aptSetHomeAllowed(bool allowed);
__attribute__((weak)) bool aptSetHomeAllowed(bool allowed) {
    (void)allowed;
    return true;
}

#ifdef PORT_CARD_TEST
static BOOL card_fault_is(const char *name) {
    const char *fault = getenv("PORT_CARD_TEST_FAULT");
    return fault != NULL && strcmp(fault, name) == 0;
}
#else
static BOOL card_fault_is(const char *name) {
    (void)name;
    return FALSE;
}
#endif

static void lock(void) {
    while (__atomic_test_and_set(&sLock, __ATOMIC_ACQUIRE)) {
        NitroPortPlatform_Sleep(100);
    }
}

static void unlock(void) {
    __atomic_clear(&sLock, __ATOMIC_RELEASE);
}

/* HOME is blocked for the whole card section: coffeepot/ctr/engineering/
 * application-lifecycle.md documents aptSetHomeAllowed(false) and the
 * filesystem-and-saves.md pitfalls call for guarding long writes with it. */
static void begin_card_section(void) {
    aptSetHomeAllowed(false);
    lock();
}

static void end_card_section(void) {
    unlock();
    aptSetHomeAllowed(true);
}

static uint32_t read_le32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static uint16_t read_le16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}

static void write_le32(unsigned char *p, uint32_t value) {
    p[0] = (unsigned char)(value & 0xffu);
    p[1] = (unsigned char)((value >> 8) & 0xffu);
    p[2] = (unsigned char)((value >> 16) & 0xffu);
    p[3] = (unsigned char)((value >> 24) & 0xffu);
}

static uint16_t crc16_ccitt(const unsigned char *data, size_t size) {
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

static uint32_t crc32_ieee(const unsigned char *data, size_t size) {
    uint32_t crc = 0xffffffffu;

    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
        }
    }
    return ~crc;
}

static BOOL chunk_footer_ok(const unsigned char *sector) {
    const unsigned char *footer = sector + SAVE_CHUNK_SIZE_FIELD - 16u;

    return read_le32(footer + 4) == SAVE_CHUNK_SIZE_FIELD &&
           read_le32(footer + 8) == SAVE_CHUNK_MAGIC &&
           SAVE_SLOT_OK(footer) &&
           crc16_ccitt(sector, SAVE_CHUNK_PAYLOAD_BYTES) == read_le16(footer + 14);
}

/* Game identity and checksum check: blank chip, or at least one of the two
 * sectors has the selected game's magic, size and CRC-16. A wrong-game .sav or a torn
 * image fails this and is never accepted by the card commands. */
BOOL PortCard_ImageValid(const unsigned char *image) {
    if (image == NULL) {
        return FALSE;
    }
    BOOL blank = TRUE;
    for (size_t i = 0; i < SAVE_BYTES; ++i) {
        if (image[i] != 0xffu) {
            blank = FALSE;
            break;
        }
    }
    if (blank) {
        return TRUE;
    }
    return chunk_footer_ok(image) || chunk_footer_ok(image + SAVE_SECTOR_BYTES);
}

static char *gen_slot_path(int slot) {
    const size_t cap = strlen(sSavePath) + 8u;
    char *path = (char *)malloc(cap);

    if (path != NULL) {
        snprintf(path, cap, "%s.gen%d", sSavePath, slot);
    }
    return path;
}

/* Write one or two pieces and check every durability step. fault names the
 * stage for host fault injection; production always writes the whole. */
static BOOL write_durable_parts(const char *path, const unsigned char *first,
                                size_t first_size, const unsigned char *second,
                                size_t second_size, const char *fault) {
    size_t want_first = first_size, want_second = second_size;
    FILE *file;
    size_t put;
    BOOL ok;

    (void)fault; /* only read by the host fault-injection build */
    if (card_fault_is("full_sd")) {
        errno = ENOSPC;
        return FALSE;
    }
#ifdef PORT_CARD_TEST
    if (card_fault_is("torn_write") && strcmp(fault, "gen") == 0) {
        want_second = second_size / 2u;
    }
    if (card_fault_is("torn_blank") && strcmp(fault, "raw") == 0) {
        want_first = first_size / 2u;
    }
#endif
    file = fopen(path, "wb");
    if (file == NULL) {
        return FALSE;
    }
    put = fwrite(first, 1, want_first, file);
    ok = put == first_size;
    if (second != NULL) {
        put = fwrite(second, 1, want_second, file);
        ok = ok && put == second_size;
    }
    if (fflush(file) != 0) {
        ok = FALSE;
    }
    if (card_fault_is("killed_flush")) {
        errno = EIO; /* fsync killed before the data reached the card */
        ok = FALSE;
    } else if (fsync(fileno(file)) != 0) {
        ok = FALSE;
    }
    if (fclose(file) != 0) {
        ok = FALSE;
    }
    return ok;
}

static void gen_header_encode(unsigned char *header, uint32_t generation) {
    write_le32(header, GEN_MAGIC);
    write_le32(header + 4, GEN_VERSION);
    write_le32(header + 8, generation);
    write_le32(header + 12, SAVE_BYTES);
    write_le32(header + 16, crc32_ieee(sImage, SAVE_BYTES));
    write_le32(header + 20, crc32_ieee(header, 20u));
}

static BOOL gen_header_decode(const unsigned char *header, uint32_t *generation,
                              uint32_t *payload_crc) {
    if (read_le32(header) != GEN_MAGIC || read_le32(header + 4) != GEN_VERSION ||
        read_le32(header + 12) != SAVE_BYTES ||
        read_le32(header + 20) != crc32_ieee(header, 20u)) {
        return FALSE;
    }
    *generation = read_le32(header + 8);
    *payload_crc = read_le32(header + 16);
    return TRUE;
}

static BOOL read_gen_header(int slot, uint32_t *generation, uint32_t *payload_crc) {
    unsigned char header[GEN_HEADER_BYTES];
    char *path = gen_slot_path(slot);
    FILE *file = path != NULL ? fopen(path, "rb") : NULL;
    BOOL ok = FALSE;

    if (file != NULL) {
        ok = fread(header, 1, sizeof(header), file) == sizeof(header) &&
             gen_header_decode(header, generation, payload_crc);
        if (fclose(file) != 0) {
            ok = FALSE;
        }
    }
    free(path);
    return ok;
}

static BOOL read_gen_payload(int slot, uint32_t expected_crc) {
    char *path = gen_slot_path(slot);
    FILE *file = path != NULL ? fopen(path, "rb") : NULL;
    BOOL ok = FALSE;

    if (file != NULL) {
        if (fseek(file, GEN_HEADER_BYTES, SEEK_SET) == 0 &&
            fread(sImage, 1, SAVE_BYTES, file) == SAVE_BYTES &&
            crc32_ieee(sImage, SAVE_BYTES) == expected_crc &&
            PortCard_ImageValid(sImage)) {
            ok = TRUE;
        }
        if (fclose(file) != 0) {
            ok = FALSE;
        }
    }
    free(path);
    return ok;
}

/* Whether the raw file still holds sImage, streamed to avoid a second
 * 512 KiB buffer on the 3DS. */
static BOOL raw_matches_image(void) {
    unsigned char buffer[4096];
    size_t pos = 0;
    FILE *file = fopen(sSavePath, "rb");
    BOOL ok = FALSE;

    if (file == NULL) {
        return FALSE;
    }
    while (pos < SAVE_BYTES) {
        const size_t count = sizeof(buffer) < SAVE_BYTES - pos ? sizeof(buffer)
                                                               : SAVE_BYTES - pos;
        if (fread(buffer, 1, count, file) != count ||
            memcmp(buffer, sImage + pos, count) != 0) {
            break;
        }
        pos += count;
    }
    ok = pos == SAVE_BYTES && fgetc(file) == EOF && !ferror(file);
    if (fclose(file) != 0) {
        ok = FALSE;
    }
    return ok;
}

/* Reload the newest intact generation into sImage. Called after a failed
 * write so the game never carries changes that did not reach the card. */
static BOOL reload_newest_generation(void) {
    uint32_t g0 = 0, g1 = 0, c0 = 0, c1 = 0;
    const BOOL v0 = read_gen_header(0, &g0, &c0);
    const BOOL v1 = read_gen_header(1, &g1, &c1);
    const int first = v0 && (!v1 || (int32_t)(g0 - g1) > 0) ? 0 : 1;
    const int second = first == 0 ? 1 : 0;
    const BOOL have_first = first == 0 ? v0 : v1;
    const BOOL have_second = second == 0 ? v0 : v1;
    const uint32_t crc_first = first == 0 ? c0 : c1;
    const uint32_t crc_second = second == 0 ? c0 : c1;

    if (have_first && read_gen_payload(first, crc_first)) {
        sActiveSlot = first;
        sGeneration = first == 0 ? g0 : g1;
        return TRUE;
    }
    if (have_second && read_gen_payload(second, crc_second)) {
        sActiveSlot = second;
        sGeneration = second == 0 ? g0 : g1;
        return TRUE;
    }
    return FALSE;
}

/* Publish sImage as generation + 1 into the slot that does not hold the
 * newest valid copy, then refresh the raw mirror. */
static BOOL publish_generation(void) {
    const int target = sActiveSlot == 0 ? 1 : 0;
    const uint32_t next = sGeneration + 1u;
    unsigned char header[GEN_HEADER_BYTES];
    char *gen_path = gen_slot_path(target);
    BOOL ok;

    if (gen_path == NULL) {
        return FALSE;
    }
    gen_header_encode(header, next);
    ok = write_durable_parts(gen_path, header, sizeof(header), sImage, SAVE_BYTES,
                             "gen");
    if (!ok) {
        /* The torn slot is removed; the other slot is still intact. */
        (void)unlink(gen_path);
        free(gen_path);
        return FALSE;
    }
    sActiveSlot = target;
    sGeneration = next;
    sFileWrites++;
    ok = write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "raw");
    if (!ok) {
        NitroPort_Log("[save] raw mirror failed; generation %lu is intact in %s",
                      (unsigned long)next, gen_path);
    }
    free(gen_path);
    return ok;
}

static BOOL read_raw_image(void) {
    long size;
    FILE *file = fopen(sSavePath, "rb");
    BOOL ok = FALSE;

    if (file == NULL) {
        return FALSE;
    }
    (void)setvbuf(file, NULL, _IONBF, 0);
    if (fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) == (long)SAVE_BYTES &&
        fseek(file, 0, SEEK_SET) == 0 &&
        fread(sImage, 1, SAVE_BYTES, file) == SAVE_BYTES) {
        ok = TRUE;
    }
    if (fclose(file) != 0) {
        ok = FALSE;
    }
    return ok;
}

static BOOL create_blank_save(void) {
    memset(sImage, 0xff, SAVE_BYTES);
    return write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "raw");
}

static BOOL open_save(void) {
    /* A CARD stream calls this twice per 256-byte page. Even a missing
     * generation costs an SD lookup, so only probe on a cold open. */
    if (sLoaded) {
        return TRUE;
    }
    if (!sSavePath) {
        return FALSE;
    }

    uint32_t g0 = 0, g1 = 0, c0 = 0, c1 = 0;
    const BOOL v0 = read_gen_header(0, &g0, &c0);
    const BOOL v1 = read_gen_header(1, &g1, &c1);
    const int first = v0 && (!v1 || (int32_t)(g0 - g1) > 0) ? 0 : 1;
    const int second = first == 0 ? 1 : 0;
    const BOOL have_first = first == 0 ? v0 : v1;
    const BOOL have_second = second == 0 ? v0 : v1;
    struct stat info;

    sIdentityBad = FALSE;
    sActiveSlot = -1;
    sGeneration = 0;

    /* A valid generation container wins, unless the raw file was replaced
     * from outside with a different valid image. */
    if (have_first && read_gen_payload(first, first == 0 ? c0 : c1)) {
        if (stat(sSavePath, &info) == 0 && S_ISREG(info.st_mode) &&
            info.st_size == (long)SAVE_BYTES && !raw_matches_image() &&
            read_raw_image() && PortCard_ImageValid(sImage)) {
            /* An externally copied save: keep it and start a fresh pair. */
            sActiveSlot = -1;
            sGeneration = 0;
            sLoaded = TRUE;
            return TRUE;
        }
        if (!raw_matches_image()) {
            (void)read_gen_payload(first, first == 0 ? c0 : c1);
        }
        sActiveSlot = first;
        sGeneration = first == 0 ? g0 : g1;
        if (!write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "raw")) {
            NitroPort_Log("[save] could not refresh the raw mirror from gen%d", first);
        }
        sLoaded = TRUE;
        return TRUE;
    }
    if (have_second && read_gen_payload(second, second == 0 ? c0 : c1)) {
        sActiveSlot = second;
        sGeneration = second == 0 ? g0 : g1;
        if (!write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "raw")) {
            NitroPort_Log("[save] could not refresh the raw mirror from gen%d", second);
        }
        sLoaded = TRUE;
        return TRUE;
    }

    /* No usable generation container: the raw image is authoritative. */
    if (stat(sSavePath, &info) != 0) {
        if (errno != ENOENT || port_save_has_backup(sSavePath)) {
            NitroPort_Log("[save] cannot open %s; check for a retained .orig backup",
                          sSavePath);
            return FALSE;
        }
        if (!create_blank_save()) {
            /* Never leave a short .sav that fails every later boot. */
            (void)unlink(sSavePath);
            return FALSE;
        }
        sLoaded = TRUE;
        return TRUE;
    }
    if (!S_ISREG(info.st_mode)) {
        return FALSE;
    }
    if (info.st_size != (long)SAVE_BYTES) {
        const char *kind = NULL;
        if (port_save_import(sSavePath, sImage, &kind)) {
            NitroPort_Log("[save] imported %s (%ld bytes); original retained as .orig",
                          kind, (long)info.st_size);
        } else if (PortSaveBackup_Recover(sImage)) {
            if (!write_durable_parts(sSavePath, sImage, SAVE_BYTES, NULL, 0u, "raw")) {
                NitroPort_Log("[save] recovered a backup but could not rewrite %s",
                              sSavePath);
                return FALSE;
            }
            NitroPort_Log("[save] recovered a corrupt save from backups");
        } else {
            NitroPort_Log("[save] %s: %ld bytes, %s; import and backup recovery "
                          "failed at %s (errno %d); original retained",
                          sSavePath, (long)info.st_size,
                          kind ? kind : "unrecognized or invalid format",
                          port_save_import_failure(), port_save_import_errno());
            return FALSE;
        }
        sLoaded = TRUE;
        return TRUE;
    }
    if (!read_raw_image()) {
        return FALSE;
    }
    if (!PortCard_ImageValid(sImage)) {
        /* Full-size but not this game's save: reject it through the card
         * commands instead of letting the game clobber it. */
        NitroPort_Log("[save] %s failed game identity and checksum validation",
                      sSavePath);
        sIdentityBad = TRUE;
    }
    sLoaded = TRUE;
    return TRUE;
}

static BOOL range_ok(u32 offset, u32 length) {
    return offset <= SAVE_BYTES && length <= SAVE_BYTES - offset;
}

static BOOL read_save(u32 offset, void *dst, u32 length) {
    if (!range_ok(offset, length) || (length && !dst) || !open_save() || sIdentityBad) {
        return FALSE;
    }
    memcpy(dst, sImage + offset, length);
    return TRUE;
}

/* Publish the whole image into the inactive generation and refresh the raw
 * mirror. On failure the newest intact generation is reloaded into sImage
 * (no RAM-only changes survive a failed commit). */
static BOOL store(u32 offset, u32 length) {
    (void)offset;
    (void)length;
    if (!publish_generation()) {
        if (!reload_newest_generation()) {
            memset(sImage, 0xff, SAVE_BYTES);
        }
        return FALSE;
    }
    return TRUE;
}

static BOOL flush_pending(void) {
    u32 lo = sPendingLo, hi = sPendingHi;
    u64 start;
    BOOL ok;

    if (lo >= hi) {
        return TRUE;
    }
    sPendingLo = SAVE_BYTES;
    sPendingHi = 0;
    if (!open_save()) {
        return FALSE;
    }
    start = NitroPortPlatform_Nanoseconds();
    ok = store(lo, hi - lo);
    if (hi - lo >= 4096) {
        NitroPort_Log("[save] %u KB into the store in %.0f ms%s", (unsigned)((hi - lo) / 1024),
                      (double)(NitroPortPlatform_Nanoseconds() - start) / 1e6,
                      ok ? "" : ": it FAILED");
    }
    return ok;
}

static void flush_locked(void) {
    if (sPendingLo < sPendingHi && sLoaded) {
        if (!flush_pending()) {
            NitroPort_Log("[save] flush failed; pending changes were discarded");
        }
    }
}

static void note_pending(u32 offset, u32 length) {
    if (offset < sPendingLo) {
        sPendingLo = offset;
    }
    if (offset + length > sPendingHi) {
        sPendingHi = offset + length;
    }
}

/* later: a page of a longer write, not its last (into the store with that) */
static BOOL write_save(u32 offset, const void *src, u32 length, BOOL program, BOOL later) {
    const unsigned char *data = (const unsigned char *)src;
    u32 i;
    if (!range_ok(offset, length) || (length && !src) || !open_save()) {
        return FALSE;
    }
    if (program) {
        for (i = 0; i < length; ++i) {
            sImage[offset + i] &= data[i];
        }
    } else {
        memcpy(sImage + offset, data, length);
    }
    note_pending(offset, length);
    return later ? TRUE : flush_pending();
}

static BOOL verify_save(u32 offset, const void *source, u32 length) {
    if (!range_ok(offset, length) || (length && !source) || !open_save()) {
        return FALSE;
    }
    return memcmp(sImage + offset, source, length) == 0 ? TRUE : FALSE;
}

/* ------------------------------------------------------ for the backups */

void PortCard_Lock(void) {
    begin_card_section();
}

void PortCard_Unlock(void) {
    end_card_section();
}

const char *PortCard_SavePath(void) {
    return sSavePath;
}

BOOL PortCard_HasData(void) {
    if (!open_save()) {
        return FALSE;
    }
    for (u32 i = 0; i < SAVE_BYTES; ++i) {
        if (sImage[i] != 0xFF) {
            return TRUE;
        }
    }
    return FALSE;
}

BOOL PortCard_CopyTo(const char *path) {
    if (!open_save() || !write_durable_parts(path, sImage, SAVE_BYTES, NULL, 0u,
                                             "backup")) {
        (void)unlink(path);
        return FALSE;
    }
    return TRUE;
}

BOOL PortCard_ReplaceFrom(const char *path) {
    long size;
    FILE *file;
    BOOL read_ok;

    if (!open_save()) {
        return FALSE;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        return FALSE;
    }
    (void)setvbuf(file, NULL, _IONBF, 0);
    const BOOL seek_ok = fseek(file, 0, SEEK_END) == 0 &&
                         (size = ftell(file)) == (long)SAVE_BYTES &&
                         fseek(file, 0, SEEK_SET) == 0;
    read_ok = seek_ok && fread(sImage, 1, SAVE_BYTES, file) == SAVE_BYTES;
    if (fclose(file) != 0) {
        read_ok = FALSE;
    }
    if (!read_ok) {
        if (!reload_newest_generation()) {
            memset(sImage, 0xff, SAVE_BYTES);
        }
        return FALSE;
    }
    note_pending(0, SAVE_BYTES);
    return flush_pending();
}

static BOOL erase_save(u32 offset, u32 length) {
    if (!range_ok(offset, length) || !open_save()) {
        return FALSE;
    }
    memset(sImage + offset, 0xff, length);
    note_pending(offset, length);
    return flush_pending();
}

static BOOL changes_save(CARDRequest request) {
    switch (request) {
    case CARD_REQ_WRITE_BACKUP:
    case CARD_REQ_PROGRAM_BACKUP:
    case CARD_REQ_ERASE_PAGE_BACKUP:
    case CARD_REQ_ERASE_SECTOR_BACKUP:
    case CARD_REQ_ERASE_SUBSECTOR_BACKUP:
    case CARD_REQ_ERASE_CHIP_BACKUP:
        return TRUE;
    default:
        return FALSE;
    }
}

/* Report an unsupported CARD request once per name. Uses NitroPort_Log
 * directly (not NitroPort_Unimplemented) so host harnesses that stub only
 * Log and Arm7Reply link cleanly. */
static void card_unsupported(const char *name) {
    static const char *sReported[8];
    static unsigned sReportedCount;
    unsigned i;
    for (i = 0; i < sReportedCount; i++) {
        if (sReported[i] == name) {
            return;
        }
    }
    if (sReportedCount < 8) {
        sReported[sReportedCount++] = name;
        NitroPort_Log("[nitro] not implemented: %s", name);
    }
}

static CARDResult execute_card_command(CARDRequest request) {
    CARDiCommandArg *cmd = sCommand;
    BOOL okay = FALSE, later = FALSE;
    if (!cmd) {
        return CARD_RESULT_NO_RESPONSE;
    }
    if (request != CARD_REQ_READ_STATUS && request != CARD_REQ_WRITE_STATUS &&
        !open_save()) {
        return CARD_RESULT_FAILURE;
    }
    if (sIdentityBad && (request == CARD_REQ_IDENTIFY ||
                         request == CARD_REQ_READ_BACKUP)) {
        /* The game's documented failure for an unidentified backup chip:
         * CARD_IdentifyBackup (IDENTIFY + 1-byte READ_BACKUP) returns FALSE,
         * flashChipDetected stays FALSE, and SaveGameNormal returns
         * WRITE_STATUS_TOTAL_FAIL before any write can clobber the image. */
        card_unsupported("CARD backup: unidentified image");
        return CARD_RESULT_UNSUPPORTED;
    }
    if (changes_save(request)) {
        PortSaveBackup_BeforeWrite();
    }
    if (request == CARD_REQ_WRITE_BACKUP) {
        /* A page of a longer write (CARDi_RequestStreamCommandCore, the
         * only one that asks for WRITE: the ARM9's task, waiting for this
         * request, has the rest of it still to go, this page included),
         * not its last: into the store with the last. */
        later = cardi_common.len > cmd->len && cardi_common.dst == cmd->dst;
    } else if (request != CARD_REQ_VERIFY_BACKUP && sPendingLo < sPendingHi &&
               !flush_pending()) {
        return CARD_RESULT_FAILURE;
    }
    if (request == CARD_REQ_IDENTIFY) {
        return cmd->type == CARD_BACKUP_TYPE_FLASH_4MBITS ? CARD_RESULT_SUCCESS
                                                          : CARD_RESULT_UNSUPPORTED;
    }
    if (cmd->type != CARD_BACKUP_TYPE_FLASH_4MBITS) {
        card_unsupported("CARD backup type: unsupported");
        return CARD_RESULT_UNSUPPORTED;
    }

    switch (request) {
    case CARD_REQ_READ_BACKUP:
        okay = read_save(cmd->src, (void *)(uintptr_t)cmd->dst, cmd->len);
        break;
    case CARD_REQ_WRITE_BACKUP:
        okay = write_save(cmd->dst, (const void *)(uintptr_t)cmd->src, cmd->len, FALSE,
                          later);
        break;
    case CARD_REQ_PROGRAM_BACKUP:
        okay = write_save(cmd->dst, (const void *)(uintptr_t)cmd->src, cmd->len, TRUE,
                          FALSE);
        break;
    case CARD_REQ_VERIFY_BACKUP:
        okay = verify_save(cmd->dst, (const void *)(uintptr_t)cmd->src, cmd->len);
        break;
    case CARD_REQ_ERASE_PAGE_BACKUP:
        okay = cmd->len <= ERASE_PAGE_BYTES && erase_save(cmd->dst, cmd->len);
        break;
    case CARD_REQ_ERASE_SECTOR_BACKUP:
        okay = cmd->len <= ERASE_SECTOR_BYTES && erase_save(cmd->dst, cmd->len);
        break;
    case CARD_REQ_ERASE_SUBSECTOR_BACKUP:
        okay = cmd->len <= ERASE_SUBSECTOR_BYTES && erase_save(cmd->dst, cmd->len);
        break;
    case CARD_REQ_ERASE_CHIP_BACKUP:
        okay = erase_save(0, SAVE_BYTES);
        break;
    case CARD_REQ_READ_STATUS:
        if (cmd->dst) {
            *(u8 *)(uintptr_t)cmd->dst = 0; /* WIP=0: no pending program */
            okay = TRUE;
        }
        break;
    case CARD_REQ_WRITE_STATUS:
        okay = TRUE;
        break;
    default:
        card_unsupported("CARD command: unsupported");
        return CARD_RESULT_UNSUPPORTED;
    }
    return okay ? CARD_RESULT_SUCCESS : CARD_RESULT_FAILURE;
}

BOOL NitroPort_SetSavePath(const char *path) {
    char *copy = NULL;
    if (path && *path) {
        size_t len = strlen(path);
        copy = (char *)malloc(len + 1);
        if (!copy) {
            NitroPort_Log("[ARM7 CARD] cannot allocate save path");
            return FALSE;
        }
        memcpy(copy, path, len + 1);
    }
    begin_card_section();
    flush_locked(); /* the old save's last changes into its generations */
    free(sSavePath);
    sSavePath = copy;
    sLoaded = FALSE;
    sIdentityBad = FALSE;
    sActiveSlot = -1;
    sGeneration = 0;
    sPendingLo = SAVE_BYTES;
    sPendingHi = 0;
    /* Validate now, before the game starts: a directory that cannot be
     * written, an unreadable existing file or a failed import must fail
     * startup rather than a later card request. open_save() leaves the
     * backend closed and the original file untouched on failure. */
    const BOOL ready = copy == NULL ? TRUE : open_save();
    if (!ready) {
        free(sSavePath);
        sSavePath = NULL;
    }
    end_card_section();
    return ready;
}

void NitroPort_HandleCard(int tag, u32 data, BOOL err) {
    CARDRequest req;
    (void)tag;
    if (!err) {
        return; /* CARD messages set the PXI error/type bit. */
    }
    if (sAwaitInitAddress) {
        sAwaitInitAddress = FALSE;
        /* Use the actual ARM9-owned command block, never an untrusted
         * pointer reconstructed from a PXI word on a 64-bit host. */
        if (data == (u32)(uintptr_t)cardi_common.cmd) {
            sCommand = cardi_common.cmd;
        }
        if (sCommand) {
            sCommand->result = CARD_RESULT_SUCCESS;
        }
        NitroPort_Arm7Reply(PXI_FIFO_TAG_FS, CARD_REQ_ACK, TRUE);
        return;
    }
    req = (CARDRequest)data;
    if (req == CARD_REQ_INIT) {
        sAwaitInitAddress = TRUE;
        return; /* ACK after ARM9 sends its shared-memory address. */
    }
    if (!sCommand) {
        sCommand = cardi_common.cmd;
    }
    if (sCommand) {
        begin_card_section();
        sCommand->result = execute_card_command(req);
        end_card_section();
    }
    NitroPort_Arm7Reply(PXI_FIFO_TAG_FS, CARD_REQ_ACK, TRUE);
}

void NitroPort_CardFlush(void) {
    /* Wait for any active card request instead of giving up after 200 ms
     * and leaving the pending bytes RAM-only before terminate/suspend. */
    begin_card_section();
    flush_locked();
    end_card_section();
}

uint32_t NitroPort_CardFileWrites(void) {
    return sFileWrites;
}