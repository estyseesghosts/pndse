/*
 * port_save_backup.c: dated copies of the save, in `backups` beside it.
 *
 *   sdmc:/3ds/<port>/backups/platinum-20261223-1915.sav
 *   sdmc:/3ds/<port>/backups/platinum-20261223-1915-auto.sav
 *
 * The player makes the first kind in the menu, and those are never deleted.
 * The second is made by save_backups before a session's first save, and only
 * the last few are kept. A failed automatic backup is retried on a later
 * write instead of disabling backups for the session.
 */

#include "port_save_backup.h"
#include "port_save_import.h"

#include <nitro_port.h>
#include <nitro_port_cheats.h>
#include <nitro_port_menu.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Declared in port_card.c; port_save_backup.h is shared with callers that
 * do not need the image validator. */
extern BOOL PortCard_ImageValid(const unsigned char *image);

enum {
    BACKUPS_MAX = 40,
    AUTO_KEPT = 5,
    PATH_BYTES = 256,
    STAMP_LETTERS = 13, /* 20261223-1915 */
    AUTO_RETRY_SECONDS = 60,
};

static const char k_auto[] = "-auto";
static const char k_ending[] = ".sav";

typedef struct {
    char stamp[STAMP_LETTERS + 1];
    BOOL automatic;
} backup;

static backup s_list[BACKUPS_MAX];
static int s_count;
static BOOL s_auto_done;       /* the session's automatic backup succeeded */
static time_t s_auto_retry_after;

/* The folder of the save, and its name without the ending. */
static BOOL split_path(char folder[PATH_BYTES], char name[64]) {
    const char *path = PortCard_SavePath();
    if (path == NULL) {
        return FALSE;
    }
    const char *slash = strrchr(path, '/');
    const char *base = slash != NULL ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    const int base_length = dot != NULL ? (int)(dot - base) : (int)strlen(base);
    const int n = snprintf(folder, PATH_BYTES, "%.*sbackups", (int)(base - path), path);
    const int m = snprintf(name, 64, "%.*s", base_length, base);
    return n > 0 && n < PATH_BYTES && m > 0 && m < 64;
}

static BOOL backup_path(const backup *entry, char out[PATH_BYTES]) {
    char folder[PATH_BYTES], name[64];
    if (!split_path(folder, name)) {
        return FALSE;
    }
    const int n = snprintf(out, PATH_BYTES, "%s/%s-%s%s%s", folder, name, entry->stamp,
                           entry->automatic ? k_auto : "", k_ending);
    return n > 0 && n < PATH_BYTES;
}

/* Reads `platinum-20261223-1915-auto.sav`. FALSE for any other file. */
static BOOL read_entry(const char *file, const char *name, backup *out) {
    const size_t name_length = strlen(name);
    if (strncmp(file, name, name_length) != 0 || file[name_length] != '-') {
        return FALSE;
    }
    const char *stamp = file + name_length + 1;
    for (int i = 0; i < STAMP_LETTERS; ++i) {
        if (i == 8 ? stamp[i] != '-' : stamp[i] < '0' || stamp[i] > '9') {
            return FALSE;
        }
    }
    const char *rest = stamp + STAMP_LETTERS;
    out->automatic = strncmp(rest, k_auto, strlen(k_auto)) == 0;
    if (strcmp(rest + (out->automatic ? strlen(k_auto) : 0), k_ending) != 0) {
        return FALSE;
    }
    memcpy(out->stamp, stamp, STAMP_LETTERS);
    out->stamp[STAMP_LETTERS] = '\0';
    return TRUE;
}

static int newest_first(const void *left, const void *right) {
    const backup *a = left, *b = right;
    const int order = strcmp(b->stamp, a->stamp);
    return order != 0 ? order : a->automatic - b->automatic;
}

/* Fills s_list. With too many files the oldest stay out of it. */
static void read_list(void) {
    char folder[PATH_BYTES], name[64];
    s_count = 0;
    if (!split_path(folder, name)) {
        return;
    }
    DIR *directory = opendir(folder);
    if (directory == NULL) {
        return;
    }
    for (struct dirent *file; (file = readdir(directory)) != NULL;) {
        backup entry;
        if (!read_entry(file->d_name, name, &entry)) {
            continue;
        }
        if (s_count == BACKUPS_MAX) {
            qsort(s_list, BACKUPS_MAX, sizeof(s_list[0]), newest_first);
            if (newest_first(&entry, &s_list[BACKUPS_MAX - 1]) >= 0) {
                continue;
            }
            --s_count;
        }
        s_list[s_count++] = entry;
    }
    (void)closedir(directory);
    qsort(s_list, (size_t)s_count, sizeof(s_list[0]), newest_first);
}

static void drop_old_automatic(void) {
    char path[PATH_BYTES];
    int seen = 0;
    for (int i = 0; i < s_count; ++i) {
        if (s_list[i].automatic && ++seen > AUTO_KEPT && backup_path(&s_list[i], path)) {
            (void)unlink(path);
        }
    }
}

static BOOL make(BOOL automatic) {
    char path[PATH_BYTES], folder[PATH_BYTES], name[64];
    backup entry = {.automatic = automatic};
    const time_t now = time(NULL);
    const struct tm *clock = localtime(&now);
    struct stat existing;

    if (clock == NULL || !split_path(folder, name) || !PortCard_HasData() ||
        strftime(entry.stamp, sizeof(entry.stamp), "%Y%m%d-%H%M", clock) != STAMP_LETTERS ||
        !backup_path(&entry, path)) {
        return FALSE;
    }
    (void)mkdir(folder, 0777);
    if (stat(path, &existing) == 0) {
        return FALSE; /* one a minute, and never over another */
    }
    const BOOL ok = PortCard_CopyTo(path);
    NitroPort_Log("[save] backup %s%s", path, ok ? "" : " FAILED");
    return ok;
}

/* Recovery for a corrupt (short or unreadable-format) live file. Called
 * with the card lock held. Newest valid dated backup wins. */
BOOL PortSaveBackup_Recover(unsigned char *image) {
    char path[PATH_BYTES];

    read_list();
    for (int i = 0; i < s_count; ++i) {
        FILE *file;
        BOOL ok = FALSE;
        if (!backup_path(&s_list[i], path)) {
            continue;
        }
        file = fopen(path, "rb");
        if (file == NULL) {
            continue;
        }
        (void)setvbuf(file, NULL, _IONBF, 0);
        if (fseek(file, 0, SEEK_END) == 0 &&
            ftell(file) == (long)PORT_SAVE_BYTES && fseek(file, 0, SEEK_SET) == 0 &&
            fread(image, 1, PORT_SAVE_BYTES, file) == PORT_SAVE_BYTES) {
            ok = PortCard_ImageValid(image);
        }
        if (fclose(file) != 0) {
            ok = FALSE;
        }
        if (ok) {
            NitroPort_Log("[save] recovered from backup %s", path);
            return TRUE;
        }
    }
    return FALSE;
}

int NitroPort_BackupMake(void) {
    PortCard_Lock();
    const BOOL ok = make(FALSE);
    PortCard_Unlock();
    return ok;
}

int NitroPort_BackupCount(void) {
    PortCard_Lock();
    read_list();
    PortCard_Unlock();
    return s_count;
}

void NitroPort_BackupName(int index, char *out, int size) {
    const char *s = s_list[index].stamp;
    (void)snprintf(out, (size_t)size, "%.4s-%.2s-%.2s %.2s:%.2s", s, s + 4, s + 6, s + 9, s + 11);
}

int NitroPort_BackupIsAutomatic(int index) {
    return s_list[index].automatic;
}

int NitroPort_BackupPutBack(int index) {
    char path[PATH_BYTES];
    const backup chosen = s_list[index];

    PortCard_Lock();
    /* The save that goes away is kept too, or nothing happens. */
    const BOOL ok = (!PortCard_HasData() || make(TRUE)) && backup_path(&chosen, path) &&
                    PortCard_ReplaceFrom(path);
    PortCard_Unlock();
    NitroPort_Log("[save] %s was %sput back", chosen.stamp, ok ? "" : "NOT ");
    return ok;
}

void PortSaveBackup_BeforeWrite(void) {
    time_t now;
    char folder[PATH_BYTES], name[64];

    if (s_auto_done || !NitroPort_Cheat(NITRO_PORT_CHEAT_SAVE_BACKUPS)) {
        return;
    }
    now = time(NULL);
    if (s_auto_retry_after != 0 && now < s_auto_retry_after) {
        return;
    }
    /* A manual or earlier automatic backup in this minute already covers it. */
    if (split_path(folder, name)) {
        char stamp[STAMP_LETTERS + 1];
        const struct tm *clock = localtime(&now);
        if (clock != NULL &&
            strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M", clock) == STAMP_LETTERS) {
            read_list();
            for (int i = 0; i < s_count; ++i) {
                if (strcmp(s_list[i].stamp, stamp) == 0) {
                    s_auto_done = TRUE;
                    s_auto_retry_after = 0;
                    return;
                }
            }
        }
    }
    if (make(TRUE)) {
        s_auto_done = TRUE;
        s_auto_retry_after = 0;
        read_list();
        drop_old_automatic();
    } else {
        /* Full SD or a temporary error: try again later in this session. */
        s_auto_retry_after = now + AUTO_RETRY_SECONDS;
        NitroPort_Log("[save] automatic backup failed; retrying later this session");
    }
}