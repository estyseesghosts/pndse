/*
 * speed.h: fast-forward. The game's frames follow each other faster than the
 * screens refresh, and only some of them are drawn. Music keeps its own pace.
 *
 * Main thread only.
 */

#ifndef KJ_APP_SPEED_H
#define KJ_APP_SPEED_H

#include <stdbool.h>
#include <stdint.h>

/* Takes the buttons of this V-blank, as DS pad bits. L and R together step
 * through the speeds, and the game doesn't see them while both are down.
 * Returns the buttons that are left. */
uint16_t kj_speed_buttons(uint16_t keys);

/* How many of the game's V-blanks go into one of the screen's: 1, 2 or 4. */
unsigned kj_speed_now(void);

/* Once for each of the game's V-blanks. False when this one should not wait
 * for the screen. */
bool kj_speed_waits(void);

#endif
