/*
 * config.c: startup-only SD-card configuration for the 3DS renderer.
 *
 *   sdmc:/3ds/<port>/config.txt
 *       # Overworld rendering resolution.
 *       # Valid values: legacy, 1x, 2x
 *       field_scale = 1x
 *
 * The parser is deliberately independent of libctru so tests/native can
 * compile it directly. kj_config_load() is called exactly once from main()
 * before kj_renderer_init(); rendering never reads the SD card.
 */

#include "app/config.h"

#include "app/keyvalue.h"
#include "diagnostics/log.h"

#include <stdio.h>
#include <string.h>

#define KJ_CONFIG_MAX_FILE 4096

static kj_field_scale s_active = KJ_FIELD_SCALE_LEGACY;

kj_config_status kj_config_parse(const char *text, size_t length, kj_field_scale *requested,
                                 kj_field_scale *effective) {
    bool found = false;
    kj_field_scale chosen = KJ_FIELD_SCALE_LEGACY;
    kj_keyvalue_reader r;
    const char *key, *value;
    size_t key_n, value_n;

    if (requested != NULL) {
        *requested = KJ_FIELD_SCALE_LEGACY;
    }
    if (effective != NULL) {
        *effective = KJ_FIELD_SCALE_LEGACY;
    }
    if (text == NULL) {
        return KJ_CONFIG_UNRECOGNIZED;
    }

    kj_keyvalue_init(&r, text, length);
    while (kj_keyvalue_next(&r, &key, &key_n, &value, &value_n)) {
        if (!kj_keyvalue_equals(key, key_n, "field_scale")) {
            continue;
        }
        if (kj_keyvalue_equals(value, value_n, "legacy")) {
            chosen = KJ_FIELD_SCALE_LEGACY;
        } else if (kj_keyvalue_equals(value, value_n, "1x")) {
            chosen = KJ_FIELD_SCALE_1X;
        } else if (kj_keyvalue_equals(value, value_n, "2x")) {
            chosen = KJ_FIELD_SCALE_2X;
        } else {
            /* An unrecognised value is reported, but never aborts startup. */
            continue;
        }
        found = true; /* last valid entry wins */
    }

    if (requested != NULL) {
        *requested = found ? chosen : KJ_FIELD_SCALE_LEGACY;
    }
    if (effective != NULL) {
        *effective = found ? chosen : KJ_FIELD_SCALE_LEGACY;
    }
    return found ? KJ_CONFIG_OK : KJ_CONFIG_UNRECOGNIZED;
}

const char *kj_config_scale_name(kj_field_scale mode) {
    switch (mode) {
    case KJ_FIELD_SCALE_1X:
        return "1x";
    case KJ_FIELD_SCALE_2X:
        return "2x";
    case KJ_FIELD_SCALE_LEGACY:
    default:
        return "legacy";
    }
}

kj_config_status kj_config_load(const char *path, kj_field_scale *requested,
                                kj_field_scale *effective) {
    kj_field_scale want = KJ_FIELD_SCALE_LEGACY, use = KJ_FIELD_SCALE_LEGACY;
    kj_config_status status;
    char buf[KJ_CONFIG_MAX_FILE + 1];
    size_t got = 0;

    if (requested != NULL) {
        *requested = KJ_FIELD_SCALE_LEGACY;
    }
    if (effective != NULL) {
        *effective = KJ_FIELD_SCALE_LEGACY;
    }
    if (path == NULL) {
        status = KJ_CONFIG_MISSING;
    } else {
        FILE *f = fopen(path, "rb");
        if (f == NULL) {
            status = KJ_CONFIG_MISSING;
        } else {
            got = fread(buf, 1, sizeof(buf) - 1, f);
            if (ferror(f)) {
                status = KJ_CONFIG_READ_ERROR;
            } else {
                size_t extra = 0;
                char c;
                if (fread(&c, 1, 1, f) == 1) {
                    extra = 1;
                }
                status = extra ? KJ_CONFIG_READ_ERROR : KJ_CONFIG_OK;
            }
            fclose(f);
        }
    }

    if (status == KJ_CONFIG_OK) {
        status = kj_config_parse(buf, got, &want, &use);
    } else {
        want = use = KJ_FIELD_SCALE_LEGACY;
    }

    s_active = use;
    if (requested != NULL) {
        *requested = want;
    }
    if (effective != NULL) {
        *effective = use;
    }
    kj_log("[config] %s: requested %s, initialized %s (%s)", path != NULL ? path : "(no path)",
           kj_config_scale_name(want), kj_config_scale_name(use),
           status == KJ_CONFIG_MISSING        ? "no file"
           : status == KJ_CONFIG_OK           ? "ok"
           : status == KJ_CONFIG_UNRECOGNIZED ? "no valid field_scale"
                                              : "read error");
    return status;
}

kj_field_scale kj_config_field_scale(void) {
    return s_active;
}

bool kj_config_requires_offscreen(void) {
    return s_active == KJ_FIELD_SCALE_2X;
}
