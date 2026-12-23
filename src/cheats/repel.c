/*
 * repel.c: which Repel to offer when one wears off, and how to ask that and
 * whether to use another of any item. The games draw the question and use the
 * item.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stddef.h>
#include <stdio.h>

/* The item numbers are the same in all three games. Weakest first. */
static const struct {
    int item;
    const char *name;
} k_repels[] = {
    {79, "Repel"},
    {76, "Super Repel"},
    {77, "Max Repel"},
};

/* Ends a string in the games' letters. */
#define TEXT_END 0xFFFF

#define REPEL_COUNT (sizeof(k_repels) / sizeof(k_repels[0]))

/* 0 until one is used: the save does not say which kind is active. */
static int s_last_used;

void NitroPort_NoteRepelUsed(int item) {
    s_last_used = item;
}

int NitroPort_RepelToOffer(void) {
    if (!NitroPort_Cheat(NITRO_PORT_CHEAT_REPEL_PROMPT)) {
        return 0;
    }
    if (s_last_used != 0 && NitroPort_GameItemCount(s_last_used) > 0) {
        return s_last_used;
    }
    for (size_t i = 0; i < REPEL_COUNT; ++i) {
        if (NitroPort_GameItemCount(k_repels[i].item) > 0) {
            return k_repels[i].item;
        }
    }
    return 0;
}

void NitroPort_RepelPromptText(int item, unsigned short out[NITRO_PORT_TEXT_MAX]) {
    char text[NITRO_PORT_TEXT_MAX];
    const char *name = k_repels[0].name;

    for (size_t i = 0; i < REPEL_COUNT; ++i) {
        if (k_repels[i].item == item) {
            name = k_repels[i].name;
        }
    }
    if (item == s_last_used) {
        snprintf(text, sizeof(text), "The Repel's effect wore off.\nUse another?");
    } else {
        snprintf(text, sizeof(text), "The Repel's effect wore off.\nUse a %s?", name);
    }
    NitroPort_EncodeText(text, out, NITRO_PORT_TEXT_MAX);
}

void NitroPort_UseAnotherText(const unsigned short *name, unsigned short out[NITRO_PORT_TEXT_MAX]) {
    static const char before[] = "Use another ";
    int at = (int)sizeof(before) - 1;

    /* The name is copied, not decoded: ASCII has no accents. */
    NitroPort_EncodeText(before, out, NITRO_PORT_TEXT_MAX);
    while (*name != TEXT_END && at < NITRO_PORT_TEXT_MAX - 2) {
        out[at++] = *name++;
    }
    NitroPort_EncodeText("?", &out[at], NITRO_PORT_TEXT_MAX - at);
}
