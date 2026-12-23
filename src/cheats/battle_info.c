/*
 * battle_info.c: the pages of text that SELECT shows in the message box while
 * the game waits for a command in battle.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define PAGE_BYTES 96
#define LINE_LETTERS 34 /* that surely fit in the box */

typedef struct {
    char text[PAGE_BYTES];
    int line; /* letters in the current line */
    int lines;
} page_text;

/* Adds words, on the next line when they don't fit in this one. What doesn't
 * fit in two lines is left out. */
static void add(page_text *page, const char *words) {
    const int length = (int)strlen(words);
    const size_t used = strlen(page->text);

    if (page->line > 0 && page->line + 2 + length > LINE_LETTERS) {
        if (page->lines == 1) {
            return;
        }
        ++page->lines;
        page->line = 0;
        snprintf(page->text + used, sizeof(page->text) - used, "\n%s", words);
    } else {
        snprintf(page->text + used, sizeof(page->text) - used, "%s%s", page->line > 0 ? "  " : "",
                 words);
        page->line += page->line > 0 ? 2 : 0;
    }
    page->line += length;
}

static void add_turns(page_text *page, const char *name, int turns) {
    char words[40];
    if (turns > 0) {
        snprintf(words, sizeof(words), "%s %d", name, turns);
        add(page, words);
    }
}

static void add_flag(page_text *page, const char *name, int on) {
    if (on) {
        add(page, name);
    }
}

static void stages_page(page_text *page, const NitroPortBattler *battler) {
    static const char *const k_who[] = {[NITRO_PORT_SIDE_PLAYER] = "You:",
                                        [NITRO_PORT_SIDE_FOE] = "Foe:",
                                        [NITRO_PORT_SIDE_ALLY] = "Ally:"};
    static const char *const k_stats[NITRO_PORT_STAGES] = {"Atk", "Def", "Spe", "SpA",
                                                           "SpD", "Acc", "Eva"};
    bool any = false;

    add(page, k_who[battler->side]);
    for (int i = 0; i < NITRO_PORT_STAGES; ++i) {
        char words[12];
        if (battler->stages[i] != 0) {
            snprintf(words, sizeof(words), "%s %+d", k_stats[i], battler->stages[i]);
            add(page, words);
            any = true;
        }
    }
    if (!any) {
        add(page, "no stat changes");
    }
}

/* Leaves the page empty when there is nothing on the field. */
static void field_page(page_text *page, const NitroPortBattleFacts *facts) {
    static const char *const k_weather[] = {"", "Rain", "Sun", "Hail", "Sandstorm", "Fog"};

    if (facts->weather != NITRO_PORT_BATTLE_CLEAR) {
        if (facts->weather_turns > 0) {
            add_turns(page, k_weather[facts->weather], facts->weather_turns);
        } else {
            add(page, k_weather[facts->weather]);
        }
    }
    add_turns(page, "Trick Room", facts->trick_room);
    add_turns(page, "Gravity", facts->gravity);
}

static void side_page(page_text *page, const NitroPortBattleSide *side, const char *whose) {
    page_text rest = {0};

    add(&rest, whose);
    const int empty = rest.line;
    add_turns(&rest, "Reflect", side->reflect);
    add_turns(&rest, "Light Screen", side->light_screen);
    add_turns(&rest, "Safeguard", side->safeguard);
    add_turns(&rest, "Mist", side->mist);
    add_turns(&rest, "Tailwind", side->tailwind);
    add_turns(&rest, "Spikes x", side->spikes);
    add_turns(&rest, "Toxic Spikes x", side->toxic_spikes);
    add_flag(&rest, "Stealth Rock", side->stealth_rock);
    if (rest.lines > 0 || rest.line > empty) {
        *page = rest;
    }
}

int NitroPort_BattleInfoPage(const NitroPortBattleFacts *facts, int page, unsigned short *out,
                             int size) {
    int left = page;

    for (int i = 0; i < facts->battler_count + 3; ++i) {
        page_text text = {0};
        const int extra = i - facts->battler_count;
        if (extra < 0) {
            stages_page(&text, &facts->battlers[i]);
        } else if (extra == 0) {
            field_page(&text, facts);
        } else {
            side_page(&text, &facts->sides[extra - 1], extra == 1 ? "Your side:" : "Foe's side:");
        }
        if (text.text[0] != '\0' && left-- == 0) {
            NitroPort_EncodeText(text.text, out, size);
            return 1;
        }
    }
    return 0;
}
