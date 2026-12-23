/*
 * ask.c: the games' side of each event, one short function apiece.
 *
 * They only pack the values in the order of events.c, so the patches in the
 * games stay one line long.
 */

#include "compat/nitro/include/nitro_port_cheats.h"

#include <stdint.h>

#define COUNT(values) ((int)(sizeof(values) / sizeof((values)[0])))
#define NATURES 25
#define SHINY_BELOW 8
/* One try in 25 has the wanted nature, so this many never fail in practice. */
#define PERSONALITY_TRIES 4000

int NitroPort_AskRepel(int active) {
    int values[] = {active != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_REPEL_CHECK, values, COUNT(values));
    return values[0];
}

void NitroPort_TellRepelEnd(void) {
    int none = 0;
    NitroPort_CheatEvent(NITRO_PORT_EVENT_REPEL_END, &none, 0);
}

void NitroPort_AskWildPick(int *species, int *level, int area, int method) {
    int values[] = {*species, *level, area, method};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_WILD_PICK, values, COUNT(values));
    *species = values[0];
    *level = values[1];
}

static int is_shiny(uint32_t trainer_id, uint32_t personality) {
    const uint32_t mixed = trainer_id ^ personality;
    return ((mixed >> 16) ^ (mixed & 0xFFFFu)) < SHINY_BELOW;
}

/* A personality with the wanted looks. The low byte decides gender and Ability
 * and is kept. The random numbers are its own: the game's must not move. */
static uint32_t find_personality(uint32_t trainer_id, uint32_t old, int shiny, int nature) {
    uint32_t random = old != 0 ? old : 1;
    for (int i = 0; i < PERSONALITY_TRIES; ++i) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        uint32_t found = (random & 0xFFFFFF00u) | (old & 0xFFu);
        if (shiny) {
            const uint32_t low = found & 0xFFFFu;
            const uint32_t trainer = (trainer_id >> 16) ^ (trainer_id & 0xFFFFu);
            found = ((trainer ^ low ^ ((random >> 16) % SHINY_BELOW)) << 16) | low;
        }
        if ((int)(found % NATURES) == nature && is_shiny(trainer_id, found) == shiny) {
            return found;
        }
    }
    return old;
}

int NitroPort_AskWildMade(int species, int level, unsigned int trainer_id,
                          unsigned int *personality) {
    const uint32_t old = *personality;
    int values[] = {species, level, is_shiny(trainer_id, old), (int)(old % NATURES)};
    if (!NitroPort_CheatEvent(NITRO_PORT_EVENT_WILD_MADE, values, COUNT(values))) {
        return 0;
    }
    *personality = find_personality(trainer_id, old, values[2], values[3]);
    return *personality != old;
}

void NitroPort_TellWildBattle(int area, int species, int level, int shiny, int catchable) {
    int values[] = {area, species, level, shiny != 0, catchable != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_WILD_BATTLE, values, COUNT(values));
}

int NitroPort_AskTrainerMon(int trainer, int ally, int slot, int count, int *species, int *level) {
    int values[] = {trainer, ally != 0, slot + 1, count, *species, *level};
    const int changed = NitroPort_CheatEvent(NITRO_PORT_EVENT_TRAINER_PARTY, values, COUNT(values));
    *species = values[4];
    *level = values[5];
    return changed;
}

int NitroPort_AskExp(int slot, int level, int fought, int full, int amount) {
    int values[] = {slot + 1, level, fought != 0, full, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_EXP, values, COUNT(values));
    return values[4];
}

void NitroPort_TellFainted(int side, int slot, int species) {
    int values[] = {side, slot + 1, species};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_FAINTED, values, COUNT(values));
}

int NitroPort_AskItemRefused(int item) {
    int values[] = {item, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BATTLE_ITEM, values, COUNT(values));
    return values[1];
}

int NitroPort_AskBallRefused(int item, int species, int shiny) {
    int values[] = {item, species, shiny != 0, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BALL_TRY, values, COUNT(values));
    return values[3];
}

int NitroPort_AskShakes(int item, int species, int shiny, int shakes) {
    int values[] = {item, species, shiny != 0, shakes};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_CATCH_ROLL, values, COUNT(values));
    return values[3];
}

int NitroPort_AskNicknameRequired(int species) {
    int values[] = {species, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_NICKNAME, values, COUNT(values));
    return values[1];
}

void NitroPort_TellBattleEnd(int result, int wild) {
    int values[] = {result, wild != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BATTLE_END, values, COUNT(values));
}

int NitroPort_AskItemKept(int item, int count, int teaching) {
    int values[] = {item, count, teaching != 0, 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ITEM_SPEND, values, COUNT(values));
    return values[3];
}

int NitroPort_AskLevelUp(int slot, int species, int level) {
    int values[] = {slot + 1, species, level, 1};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_LEVEL_UP, values, COUNT(values));
    return values[3];
}

void NitroPort_AskGift(int *species, int *level, int egg) {
    int values[] = {*species, *level, egg != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_GIFT, values, COUNT(values));
    *species = values[0];
    *level = values[1];
}

static int s_in_warp;

void NitroPort_TellMapEnter(int map, int area, int warp) {
    int values[] = {map, area, warp != 0};
    s_in_warp = warp != 0;
    NitroPort_CheatEvent(NITRO_PORT_EVENT_MAP_ENTER, values, COUNT(values));
    s_in_warp = 0;
}

int NitroPort_CheatInWarp(void) {
    return s_in_warp;
}

void NitroPort_TellBlackout(void) {
    int none = 0;
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BLACKOUT, &none, 0);
}

void NitroPort_TellBattleStart(int wild, int trainer, int is_double) {
    int values[] = {wild != 0, trainer, is_double != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_BATTLE_START, values, COUNT(values));
}

void NitroPort_TellTurnStart(int turn) {
    int values[] = {turn};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_TURN_START, values, COUNT(values));
}

int NitroPort_AskAccuracy(int side, int target, int move, int chance) {
    int values[] = {side, target, move, chance};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ACCURACY, values, COUNT(values));
    return values[3];
}

int NitroPort_AskCritical(int side, int target, int move, int critical) {
    int values[] = {side, target, move, critical != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_CRITICAL, values, COUNT(values));
    return values[3];
}

int NitroPort_AskDamage(int side, int target, int move, int species, int hp, int critical,
                        int amount) {
    int values[] = {side, target, move, species, hp, critical != 0, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_DAMAGE, values, COUNT(values));
    return values[6];
}

int NitroPort_AskPpSpend(int side, int move, int amount) {
    int values[] = {side, move, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_PP_SPEND, values, COUNT(values));
    return values[2];
}

int NitroPort_AskEscape(int escapes) {
    int values[] = {escapes != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_RUN_TRY, values, COUNT(values));
    return values[0];
}

int NitroPort_AskObeyLimit(int level, int limit) {
    int values[] = {level, limit};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_OBEY, values, COUNT(values));
    return values[1];
}

int NitroPort_AskPrizeMoney(int won, int amount) {
    int values[] = {won != 0, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_PRIZE_MONEY, values, COUNT(values));
    return values[1];
}

int NitroPort_AskEvGain(int slot, int stat, int amount) {
    int values[] = {slot + 1, stat, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_EV_GAIN, values, COUNT(values));
    return values[2];
}

int NitroPort_AskFriendship(int species, int current, int amount) {
    int values[] = {species, current, amount};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_FRIENDSHIP, values, COUNT(values));
    return values[2];
}

int NitroPort_AskEncounter(int method, int rate, int met) {
    int values[] = {method, rate, met != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_ENCOUNTER, values, COUNT(values));
    return values[2];
}

int NitroPort_AskBite(int bites) {
    int values[] = {bites != 0};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_FISHING_BITE, values, COUNT(values));
    return values[0];
}

void NitroPort_TellStep(int map, int x, int y) {
    int values[] = {map, x, y};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_STEP, values, COUNT(values));
}

int NitroPort_AskEggCycleDone(int steps, int length) {
    int values[] = {length};
    if (!NitroPort_CheatEvent(NITRO_PORT_EVENT_EGG_CYCLE, values, COUNT(values))) {
        return steps == length;
    }
    return steps >= values[0]; /* the steps may already be past a shorter cycle */
}

int NitroPort_AskShopPrice(int item, int price) {
    int values[] = {item, price};
    NitroPort_CheatEvent(NITRO_PORT_EVENT_SHOP_PRICE, values, COUNT(values));
    return values[1];
}
