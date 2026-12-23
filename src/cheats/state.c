/*
 * state.c: the records, oldest first, each with a checksum of its own.
 *
 *   "KJC1"  then for each record, as little-endian 32-bit numbers:
 *   trainer, counter, checksum, length, checksum of all that and the data, data
 */

#include "cheats/state.h"

#include "diagnostics/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "KJC1"
#define MAGIC_BYTES 4
#define HEAD_BYTES 20

typedef struct {
    kj_state_key key;
    uint32_t length;
    uint8_t data[KJ_STATE_BYTES];
} record;

typedef struct {
    char path[192];
    int count;
    record records[KJ_STATE_RECORDS];
} state;

static state *s_state;

static uint32_t checksum(uint32_t hash, const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        hash = (hash ^ data[i]) * 16777619u; /* FNV-1a */
    }
    return hash;
}

static void put_u32(uint8_t *out, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

static uint32_t get_u32(const uint8_t *in) {
    return in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24;
}

static void make_head(const record *r, uint8_t head[HEAD_BYTES]) {
    put_u32(head, r->key.trainer);
    put_u32(head + 4, r->key.counter);
    put_u32(head + 8, r->key.checksum);
    put_u32(head + 12, r->length);
    put_u32(head + 16, checksum(checksum(2166136261u, head, 16), r->data, r->length));
}

static bool read_record(FILE *file, record *r) {
    uint8_t head[HEAD_BYTES], expected[HEAD_BYTES];
    if (fread(head, 1, sizeof(head), file) != sizeof(head)) {
        return false;
    }
    r->key = (kj_state_key){get_u32(head), get_u32(head + 4), get_u32(head + 8)};
    r->length = get_u32(head + 12);
    if (r->length > KJ_STATE_BYTES || fread(r->data, 1, r->length, file) != r->length) {
        return false;
    }
    make_head(r, expected);
    return memcmp(head, expected, sizeof(head)) == 0;
}

/* Keeps every whole record up to the first damaged one. */
static bool read_file(const char *path) {
    char magic[MAGIC_BYTES];
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    const bool ours = fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
                      memcmp(magic, MAGIC, sizeof(magic)) == 0;
    s_state->count = 0;
    while (ours && s_state->count < KJ_STATE_RECORDS &&
           read_record(file, &s_state->records[s_state->count])) {
        ++s_state->count;
    }
    fclose(file);
    return s_state->count > 0;
}

static void new_path(char *out, size_t size) {
    snprintf(out, size, "%s.new", s_state->path);
}

bool kj_state_open(const char *path) {
    char other[200];

    kj_state_close();
    s_state = calloc(1, sizeof(*s_state));
    if (s_state == NULL) {
        kj_log("[cheats] no memory to remember things");
        return false;
    }
    snprintf(s_state->path, sizeof(s_state->path), "%s", path);
    new_path(other, sizeof(other));
    /* Only the new file is left when the power went between the two steps of
     * replacing the old one. */
    if (!read_file(path)) {
        read_file(other);
    }
    return true;
}

kj_state_match kj_state_find(const kj_state_key *key, const uint8_t **data, size_t *length) {
    const record *best = NULL;
    kj_state_match nothing = KJ_STATE_NONE;

    *data = NULL;
    *length = 0;
    for (int i = 0; s_state != NULL && i < s_state->count; ++i) {
        const record *r = &s_state->records[i];
        if (memcmp(&r->key, key, sizeof(*key)) == 0) {
            best = r;
            break;
        }
        if (r->key.trainer != key->trainer) {
            continue;
        }
        if (r->key.counter >= key->counter) {
            nothing = KJ_STATE_LATER;
        } else if (best == NULL || r->key.counter >= best->key.counter) {
            best = r;
        }
    }
    if (best == NULL) {
        return nothing;
    }
    *data = best->data;
    *length = best->length;
    return memcmp(&best->key, key, sizeof(*key)) == 0 ? KJ_STATE_EXACT : KJ_STATE_EARLIER;
}

static bool write_file(const char *path) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    bool ok = fwrite(MAGIC, 1, MAGIC_BYTES, file) == MAGIC_BYTES;
    for (int i = 0; ok && i < s_state->count; ++i) {
        const record *r = &s_state->records[i];
        uint8_t head[HEAD_BYTES];
        make_head(r, head);
        ok = fwrite(head, 1, sizeof(head), file) == sizeof(head) &&
             fwrite(r->data, 1, r->length, file) == r->length;
    }
    return fclose(file) == 0 && ok;
}

static void drop_record(int index) {
    --s_state->count;
    memmove(&s_state->records[index], &s_state->records[index + 1],
            (size_t)(s_state->count - index) * sizeof(record));
}

bool kj_state_store(const kj_state_key *key, const uint8_t *data, size_t length) {
    char other[200];

    if (s_state == NULL || length > KJ_STATE_BYTES) {
        return false;
    }
    for (int i = s_state->count - 1; i >= 0; --i) {
        if (memcmp(&s_state->records[i].key, key, sizeof(*key)) == 0) {
            drop_record(i);
        }
    }
    if (s_state->count == KJ_STATE_RECORDS) {
        drop_record(0);
    }
    record *r = &s_state->records[s_state->count++];
    r->key = *key;
    r->length = (uint32_t)length;
    memcpy(r->data, data, length);

    /* The SD card can't replace a file in one step, so the old one goes first. */
    new_path(other, sizeof(other));
    if (!write_file(other)) {
        kj_log("[cheats] %s can't be written", other);
        remove(other);
        return false;
    }
    remove(s_state->path);
    if (rename(other, s_state->path) != 0) {
        kj_log("[cheats] %s can't be replaced", s_state->path);
        return false;
    }
    return true;
}

void kj_state_close(void) {
    free(s_state);
    s_state = NULL;
}
