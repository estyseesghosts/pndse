/*
 * port_save_backup.h: what the backups need from the save's owner, port_card.c.
 */

#ifndef PORT_SAVE_BACKUP_H_
#define PORT_SAVE_BACKUP_H_

#include <nitro.h>

/* Everything else here needs the lock, except BeforeWrite, which is called with
 * it held. */
void PortCard_Lock(void);
void PortCard_Unlock(void);

/* The save's path, or NULL. Valid until the path is set again. */
const char *PortCard_SavePath(void);
/* Whether the save holds anything but an empty chip. */
BOOL PortCard_HasData(void);
/* Writes the save, with everything the game has written to it, to a new file.
 * Leaves nothing behind when it fails. */
BOOL PortCard_CopyTo(const char *path);
/* Replaces the whole save with a file of the same size. The game still has the
 * old one in memory and must not go on. */
BOOL PortCard_ReplaceFrom(const char *path);

/* The first change of a session is about to reach the save. */
void PortSaveBackup_BeforeWrite(void);

#endif
