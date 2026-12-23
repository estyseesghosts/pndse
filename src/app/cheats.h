#ifndef KJ_APP_CHEATS_H
#define KJ_APP_CHEATS_H

#include <stddef.h>
#include <stdint.h>

/* Pure parser, usable by native tests: one bit per NitroPortCheat that `text`
 * turns on. The last valid line for a cheat wins. Lines that name no cheat or
 * have neither `on` nor `off` are logged and counted in `*rejected`. */
uint32_t kj_cheats_parse(const char *text, size_t length, unsigned *rejected);

/* Reads the switches once during startup. Without the file all are off. */
void kj_cheats_load(const char *path);

#endif
