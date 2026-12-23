/*
 * events.c: the table of events.
 */

#include "cheats/events.h"

#include "compat/nitro/include/nitro_port_cheats.h"

#include <string.h>

#define SPECIES_MAX 493
#define LEVEL_MAX 100
#define NATURE_MAX 24
#define EXP_MAX 1640000 /* the most any species needs for level 100 */

#define MONEY_MAX 999999
#define CHANCE_MAX 1000 /* the games go past 100 */
#define DAMAGE_MAX 9999
#define PP_MAX 64
#define EV_MAX 255
#define FRIENDSHIP_MAX 255
#define EGG_CYCLE_MAX 255
#define MOVE_MAX 467
#define ITEM_MAX 536
#define ABILITY_MAX 123
#define ELEMENT_MAX 17
#define IV_MAX 31
#define STACK_MAX 99
#define COINS_MAX 50000
#define WEATHER_MAX 5
#define SWARM_MAX 64

#define SEES(n) {.name = (n)}
#define SEES_BOOL(n) {.name = (n), .is_bool = true}
#define SETS(n, lo, hi) {.name = (n), .min = (lo), .max = (hi), .writable = true}
#define SETS_BOOL(n) {.name = (n), .max = 1, .is_bool = true, .writable = true}

_Static_assert(NITRO_PORT_EVENT_COUNT <= 64, "scripts.c keeps one bit for each event");

static const kj_event s_events[NITRO_PORT_EVENT_COUNT] = {
    [NITRO_PORT_EVENT_REPEL_CHECK] = {"repel_check", {SETS_BOOL("active")}, false},
    [NITRO_PORT_EVENT_REPEL_END] = {"repel_end", {{0}}, false, true},
    [NITRO_PORT_EVENT_WILD_PICK] = {"wild_pick",
                                    {SETS("species", 1, SPECIES_MAX), SETS("level", 1, LEVEL_MAX),
                                     SEES("area"), SEES("method")},
                                    false},
    [NITRO_PORT_EVENT_WILD_MADE] = {"wild_made",
                                    {SEES("species"), SEES("level"), SETS_BOOL("shiny"),
                                     SETS("nature", 0, NATURE_MAX)},
                                    false},
    [NITRO_PORT_EVENT_WILD_BATTLE] = {"wild_battle",
                                      {SEES("area"), SEES("species"), SEES("level"),
                                       SEES_BOOL("shiny"), SEES_BOOL("catchable")},
                                      false},
    [NITRO_PORT_EVENT_TRAINER_PARTY] = {"trainer_party",
                                        {SEES("trainer"), SEES_BOOL("ally"), SEES("slot"),
                                         SEES("count"), SETS("species", 1, SPECIES_MAX),
                                         SETS("level", 1, LEVEL_MAX)},
                                        false},
    [NITRO_PORT_EVENT_EXP] = {"exp",
                              {SEES("slot"), SEES("level"), SEES_BOOL("fought"), SEES("full"),
                               SETS("amount", 0, EXP_MAX)},
                              false},
    [NITRO_PORT_EVENT_FAINTED] = {"fainted", {SEES("side"), SEES("slot"), SEES("species")}, false},
    [NITRO_PORT_EVENT_BATTLE_ITEM] = {"battle_item", {SEES("item"), SETS_BOOL("refuse")}, false},
    [NITRO_PORT_EVENT_BALL_TRY] = {"ball_try",
                                   {SEES("item"), SEES("species"), SEES_BOOL("shiny"),
                                    SETS_BOOL("refuse")},
                                   false},
    [NITRO_PORT_EVENT_CATCH_ROLL] = {"catch_roll",
                                     {SEES("item"), SEES("species"), SEES_BOOL("shiny"),
                                      SETS("shakes", 0, 4)},
                                     false},
    [NITRO_PORT_EVENT_NICKNAME] = {"nickname", {SEES("species"), SETS_BOOL("required")}, false},
    [NITRO_PORT_EVENT_BATTLE_END] = {"battle_end", {SEES("result"), SEES_BOOL("wild")}, true, true},
    [NITRO_PORT_EVENT_ITEM_SPEND] = {"item_spend",
                                     {SEES("item"), SEES("count"), SEES_BOOL("teaching"),
                                      SETS_BOOL("keep")},
                                     false},
    [NITRO_PORT_EVENT_LEVEL_UP] =
        {"level_up", {SEES("slot"), SEES("species"), SEES("level"), SETS_BOOL("allow")}, false},
    [NITRO_PORT_EVENT_GIFT] = {"gift",
                               {SETS("species", 1, SPECIES_MAX), SETS("level", 1, LEVEL_MAX),
                                SEES_BOOL("egg")},
                               false},
    [NITRO_PORT_EVENT_MAP_ENTER] = {"map_enter",
                                    {SEES("map"), SEES("area"), SEES_BOOL("warp")},
                                    true,
                                    true},
    [NITRO_PORT_EVENT_BLACKOUT] = {"blackout", {{0}}, true, true},
    [NITRO_PORT_EVENT_BATTLE_START] = {"battle_start",
                                       {SEES_BOOL("wild"), SEES("trainer"), SEES_BOOL("double")},
                                       false},
    [NITRO_PORT_EVENT_TURN_START] = {"turn_start", {SEES("turn")}, false},
    [NITRO_PORT_EVENT_ACCURACY] = {"accuracy",
                                   {SEES("side"), SEES("target"), SEES("move"),
                                    SETS("chance", 0, CHANCE_MAX)},
                                   false},
    [NITRO_PORT_EVENT_CRITICAL] =
        {"critical", {SEES("side"), SEES("target"), SEES("move"), SETS_BOOL("critical")}, false},
    [NITRO_PORT_EVENT_DAMAGE] = {"damage",
                                 {SEES("side"), SEES("target"), SEES("move"), SEES("species"),
                                  SEES("hp"), SEES_BOOL("critical"), SETS("amount", 1, DAMAGE_MAX)},
                                 false},
    [NITRO_PORT_EVENT_PP_SPEND] = {"pp_spend",
                                   {SEES("side"), SEES("move"), SETS("amount", 0, PP_MAX)},
                                   false},
    [NITRO_PORT_EVENT_RUN_TRY] = {"run_try", {SETS_BOOL("escapes")}, false},
    [NITRO_PORT_EVENT_OBEY] = {"obey", {SEES("level"), SETS("limit", 1, LEVEL_MAX)}, false},
    [NITRO_PORT_EVENT_PRIZE_MONEY] = {"prize_money",
                                      {SEES_BOOL("won"), SETS("amount", 0, MONEY_MAX)},
                                      false},
    [NITRO_PORT_EVENT_EV_GAIN] = {"ev_gain",
                                  {SEES("slot"), SEES("stat"), SETS("amount", 0, EV_MAX)},
                                  false},
    [NITRO_PORT_EVENT_FRIENDSHIP] = {"friendship",
                                     {SEES("species"), SEES("current"),
                                      SETS("amount", -FRIENDSHIP_MAX, FRIENDSHIP_MAX)},
                                     false},
    [NITRO_PORT_EVENT_ENCOUNTER] = {"encounter",
                                    {SEES("method"), SEES("rate"), SETS_BOOL("met")},
                                    false},
    [NITRO_PORT_EVENT_FISHING_BITE] = {"fishing_bite", {SETS_BOOL("bites")}, false},
    [NITRO_PORT_EVENT_STEP] = {"step", {SEES("map"), SEES("x"), SEES("y")}, true, true},
    [NITRO_PORT_EVENT_EGG_CYCLE] = {"egg_cycle", {SETS("steps", 1, EGG_CYCLE_MAX)}, false},
    [NITRO_PORT_EVENT_SHOP_PRICE] = {"shop_price",
                                     {SEES("item"), SETS("price", 1, MONEY_MAX)},
                                     false},
    [NITRO_PORT_EVENT_EVOLUTION] = {"evolution",
                                    {SEES("species"), SEES("level"), SEES("held"), SEES("item"),
                                     SETS("into", 0, SPECIES_MAX)}},
    [NITRO_PORT_EVENT_LEARN_MOVE] = {"learn_move",
                                     {SEES("species"), SEES("form"), SETS("level", 1, LEVEL_MAX),
                                      SETS("move", 1, MOVE_MAX)}},
    [NITRO_PORT_EVENT_TM_CHECK] = {"tm_check",
                                   {SEES("species"), SEES("form"), SEES("number"), SEES_BOOL("hm"),
                                    SETS_BOOL("can")}},
    [NITRO_PORT_EVENT_POKEMON_MADE] = {"pokemon_made",
                                       {SEES("origin"), SEES("species"), SEES("level"),
                                        SETS("iv_hp", 0, IV_MAX), SETS("iv_attack", 0, IV_MAX),
                                        SETS("iv_defense", 0, IV_MAX), SETS("iv_speed", 0, IV_MAX),
                                        SETS("iv_sp_attack", 0, IV_MAX),
                                        SETS("iv_sp_defense", 0, IV_MAX),
                                        SETS("nature", 0, NATURE_MAX), SETS_BOOL("shiny"),
                                        SETS_BOOL("second_ability")}},
    [NITRO_PORT_EVENT_MOVESET] = {"moveset",
                                  {SEES("origin"), SEES("trainer"), SEES("species"), SEES("level"),
                                   SETS("move1", 0, MOVE_MAX), SETS("move2", 0, MOVE_MAX),
                                   SETS("move3", 0, MOVE_MAX), SETS("move4", 0, MOVE_MAX),
                                   SETS("item", 0, ITEM_MAX)}},
    [NITRO_PORT_EVENT_ITEM_FOUND] = {"item_found",
                                     {SEES("place"), SEES_BOOL("hidden"), SETS("item", 1, ITEM_MAX),
                                      SETS("count", 1, STACK_MAX)}},
    [NITRO_PORT_EVENT_ITEM_GIVEN] = {"item_given",
                                     {SEES("place"), SETS("item", 1, ITEM_MAX),
                                      SETS("count", 1, STACK_MAX)}},
    [NITRO_PORT_EVENT_HELD_ITEM] = {"held_item",
                                    {SEES("species"), SEES("level"), SETS("item", 0, ITEM_MAX)}},
    [NITRO_PORT_EVENT_EFFECT_CHANCE] = {"effect_chance",
                                        {SEES("side"), SEES("target"), SEES("move"),
                                         SETS("chance", 0, 100)}},
    [NITRO_PORT_EVENT_STATUS] = {"status",
                                 {SEES("side"), SEES("target"), SEES("move"), SEES("status"),
                                  SEES("already"), SETS_BOOL("refuse")}},
    [NITRO_PORT_EVENT_TYPE_MATCHUP] = {"type_matchup",
                                       {SEES("attack"), SEES("defend"), SETS("percent", 0, 200)}},
    [NITRO_PORT_EVENT_MOVE_DATA] = {"move_data",
                                    {SEES("move"), SETS("power", 0, 250), SETS("accuracy", 0, 100),
                                     SETS("element", 0, ELEMENT_MAX), SETS("pp", 1, 40),
                                     SETS("chance", 0, 100), SETS("kind", 0, 2)}},
    [NITRO_PORT_EVENT_SPECIES_DATA] =
        {"species_data",
         {SEES("species"), SEES("form"), SETS("hp", 1, 255), SETS("attack", 1, 255),
          SETS("defense", 1, 255), SETS("speed", 1, 255), SETS("sp_attack", 1, 255),
          SETS("sp_defense", 1, 255), SETS("element1", 0, ELEMENT_MAX),
          SETS("element2", 0, ELEMENT_MAX), SETS("ability1", 1, ABILITY_MAX),
          SETS("ability2", 0, ABILITY_MAX), SETS("catch_rate", 1, 255)}},
    [NITRO_PORT_EVENT_SWITCH_IN] = {"switch_in",
                                    {SEES("side"), SEES("slot"), SEES("species"), SEES("level"),
                                     SEES("hp")}},
    [NITRO_PORT_EVENT_TRAINER_AI] = {"trainer_ai",
                                     {SEES("trainer"), SEES("side"), SETS_BOOL("basic"),
                                      SETS_BOOL("strong"), SETS_BOOL("expert")}},
    [NITRO_PORT_EVENT_TRAINER_ITEM] = {"trainer_item",
                                       {SEES("trainer"), SEES("slot"), SETS("item", 0, ITEM_MAX)}},
    [NITRO_PORT_EVENT_HOTKEY] = {"hotkey", {SEES("button"), SEES_BOOL("with_b")}, true, true},
    [NITRO_PORT_EVENT_HOUR] = {"hour", {SETS("hour", 0, 23)}},
    [NITRO_PORT_EVENT_WEATHER] = {"weather", {SEES("map"), SETS("weather", 0, WEATHER_MAX)}},
    [NITRO_PORT_EVENT_BADGE_CHECK] = {"badge_check", {SEES("badge"), SETS_BOOL("has")}},
    [NITRO_PORT_EVENT_COINS_WON] = {"coins_won", {SETS("amount", 0, COINS_MAX)}},
    [NITRO_PORT_EVENT_BERRY_GROWTH] = {"berry_growth", {SETS("percent", 0, 1000)}},
    [NITRO_PORT_EVENT_SAFARI_BALLS] = {"safari_balls", {SETS("balls", 1, 99)}},
    [NITRO_PORT_EVENT_ROAMER] = {"roamer", {SEES("species"), SETS_BOOL("here")}},
    [NITRO_PORT_EVENT_SWARM] = {"swarm", {SEES("choices"), SETS("choice", 1, SWARM_MAX)}},
    [NITRO_PORT_EVENT_STARTER] = {"starter", {SEES("slot"), SETS("species", 1, SPECIES_MAX)}},
    [NITRO_PORT_EVENT_TRAINER_SEES] = {"trainer_sees",
                                       {SEES("trainer"), SEES_BOOL("beaten"), SETS_BOOL("battle")}},
};

const kj_event *kj_event_get(int index) {
    return &s_events[index];
}

int kj_event_find(const char *name) {
    for (int i = 0; i < NITRO_PORT_EVENT_COUNT; ++i) {
        if (strcmp(s_events[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

size_t kj_event_field_count(const kj_event *event) {
    size_t count = 0;
    while (count < KJ_EVENT_MAX_FIELDS && event->fields[count].name != NULL) {
        ++count;
    }
    return count;
}

const kj_event_field *kj_event_find_field(const kj_event *event, const char *name) {
    const size_t count = kj_event_field_count(event);
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(event->fields[i].name, name) == 0) {
            return &event->fields[i];
        }
    }
    return NULL;
}
