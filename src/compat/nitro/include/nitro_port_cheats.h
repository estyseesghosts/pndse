/*
 * nitro_port_cheats.h: what the patched games ask cheats about.
 *
 * The player turns cheats on in sdmc:/3ds/<port>/cheats/cheats.txt, read at
 * startup and after a change in the menu by src/app/cheats.c. All are off without that file, and
 * the game then behaves as it always did.
 *
 * Switches are plain on/off answers, cheap enough to ask every frame. Events
 * run Lua, so the game must raise them at most a few times per step or battle
 * action. A cheat changes the answer the game gets, never a stored option.
 */

#ifndef NITRO_PORT_CHEATS_H_
#define NITRO_PORT_CHEATS_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NITRO_PORT_CHEAT_FAST_TEXT,          /* messages print a page at a time */
    NITRO_PORT_CHEAT_FAST_HP_BARS,       /* HP and Exp. bars move faster */
    NITRO_PORT_CHEAT_NO_LOW_HP_BEEP,     /* no alarm at low HP */
    NITRO_PORT_CHEAT_ALWAYS_RUN,         /* run without B; B walks */
    NITRO_PORT_CHEAT_WALK_THROUGH_WALLS, /* nothing blocks a step on foot */
    NITRO_PORT_CHEAT_HM_WITHOUT_MOVE,    /* an owned HM works untaught */
    NITRO_PORT_CHEAT_FAST_HEAL,          /* short Pokemon Center animation */
    NITRO_PORT_CHEAT_SET_MODE,           /* no free switch after a knockout */
    NITRO_PORT_CHEAT_TYPE_HINTS,         /* effectiveness on the move buttons */
    NITRO_PORT_CHEAT_REPEL_PROMPT,       /* offer another when a Repel ends */
    NITRO_PORT_CHEAT_MENU,               /* SELECT opens the port's own menu */
    NITRO_PORT_CHEAT_BIKE_ANYWHERE,      /* the Bicycle works indoors */
    NITRO_PORT_CHEAT_FLY_ANYWHERE,       /* Fly works indoors and in caves */
    NITRO_PORT_CHEAT_LIGHT_CAVES,        /* dark caves are lit without Flash */
    NITRO_PORT_CHEAT_FAST_WALK,          /* walking and surfing at running speed */
    NITRO_PORT_CHEAT_FORGET_HMS,         /* HM moves can be forgotten */
    NITRO_PORT_CHEAT_FAST_FORWARD,       /* L and R together change the speed */
    NITRO_PORT_CHEAT_SKIP_SCENES,        /* holding B hurries scenes along */
    NITRO_PORT_CHEAT_BATTLE_INFO,        /* SELECT in battle shows stat changes */
    NITRO_PORT_CHEAT_SAVE_BACKUPS,       /* copy the save before the first change */
    NITRO_PORT_CHEAT_USE_ANOTHER,        /* offer another of an item just used */
    NITRO_PORT_CHEAT_COUNT,
} NitroPortCheat;

/* Returns 1 when the player has turned `cheat` on, otherwise 0. */
int NitroPort_Cheat(NitroPortCheat cheat);

/*
 * The events, each with its values in order. "=" marks the ones a script may
 * change. src/cheats/events.c gives their names in Lua and their ranges.
 */
typedef enum {
    NITRO_PORT_EVENT_REPEL_CHECK,   /* active= */
    NITRO_PORT_EVENT_REPEL_END,     /* none */
    NITRO_PORT_EVENT_WILD_PICK,     /* species=, level=, area, method */
    NITRO_PORT_EVENT_WILD_MADE,     /* species, level, shiny=, nature= */
    NITRO_PORT_EVENT_WILD_BATTLE,   /* area, species, level, shiny, catchable */
    NITRO_PORT_EVENT_TRAINER_PARTY, /* trainer, ally, slot, count, species=, level= */
    NITRO_PORT_EVENT_EXP,           /* slot, level, fought, full, amount= */
    NITRO_PORT_EVENT_FAINTED,       /* side, slot, species */
    NITRO_PORT_EVENT_BATTLE_ITEM,   /* item, refuse= */
    NITRO_PORT_EVENT_BALL_TRY,      /* item, species, shiny, refuse= */
    NITRO_PORT_EVENT_CATCH_ROLL,    /* item, species, shiny, shakes= */
    NITRO_PORT_EVENT_NICKNAME,      /* species, required= */
    NITRO_PORT_EVENT_BATTLE_END,    /* result, wild */
    NITRO_PORT_EVENT_ITEM_SPEND,    /* item, count, teaching, keep= */
    NITRO_PORT_EVENT_LEVEL_UP,      /* slot, species, level, allow= */
    NITRO_PORT_EVENT_GIFT,          /* species=, level=, egg */
    NITRO_PORT_EVENT_MAP_ENTER,     /* map, area, warp */
    NITRO_PORT_EVENT_BLACKOUT,      /* none */
    NITRO_PORT_EVENT_BATTLE_START,  /* wild, trainer, double */
    NITRO_PORT_EVENT_TURN_START,    /* turn */
    NITRO_PORT_EVENT_ACCURACY,      /* side, target, move, chance= */
    NITRO_PORT_EVENT_CRITICAL,      /* side, target, move, critical= */
    NITRO_PORT_EVENT_DAMAGE,        /* side, target, move, species, hp, critical, amount= */
    NITRO_PORT_EVENT_PP_SPEND,      /* side, move, amount= */
    NITRO_PORT_EVENT_RUN_TRY,       /* escapes= */
    NITRO_PORT_EVENT_OBEY,          /* level, limit= */
    NITRO_PORT_EVENT_PRIZE_MONEY,   /* won, amount= */
    NITRO_PORT_EVENT_EV_GAIN,       /* slot, stat, amount= */
    NITRO_PORT_EVENT_FRIENDSHIP,    /* species, current, amount= */
    NITRO_PORT_EVENT_ENCOUNTER,     /* method, rate, met= */
    NITRO_PORT_EVENT_FISHING_BITE,  /* bites= */
    NITRO_PORT_EVENT_STEP,          /* map, x, y */
    NITRO_PORT_EVENT_EGG_CYCLE,     /* steps= */
    NITRO_PORT_EVENT_SHOP_PRICE,    /* item, price= */
    NITRO_PORT_EVENT_EVOLUTION,     /* species, level, held, item, reason, into= */
    NITRO_PORT_EVENT_LEARN_MOVE,    /* species, form, level=, move= */
    NITRO_PORT_EVENT_TM_CHECK,      /* species, form, number, hm, can= */
    NITRO_PORT_EVENT_POKEMON_MADE,  /* origin, species, level, iv_hp= ... iv_sp_defense=,
                                       nature=, shiny=, second_ability= */
    NITRO_PORT_EVENT_MOVESET,       /* origin, trainer, species, level, move1= ... move4=, item= */
    NITRO_PORT_EVENT_ITEM_FOUND,    /* place, hidden, item=, count= */
    NITRO_PORT_EVENT_ITEM_GIVEN,    /* place, item=, count= */
    NITRO_PORT_EVENT_HELD_ITEM,     /* species, level, item= */
    NITRO_PORT_EVENT_EFFECT_CHANCE, /* side, target, move, chance= */
    NITRO_PORT_EVENT_STATUS,        /* side, target, move, status, refuse= */
    NITRO_PORT_EVENT_TYPE_MATCHUP,  /* attack, defend, percent= */
    NITRO_PORT_EVENT_MOVE_DATA,     /* move, power=, accuracy=, element=, pp=, chance=, kind= */
    NITRO_PORT_EVENT_SPECIES_DATA,  /* species, form, hp= ... sp_defense=, element1=, element2=,
                                       ability1=, ability2=, catch_rate= */
    NITRO_PORT_EVENT_SWITCH_IN,     /* side, slot, species, level, hp */
    NITRO_PORT_EVENT_TRAINER_AI,    /* trainer, side, basic=, strong=, expert= */
    NITRO_PORT_EVENT_TRAINER_ITEM,  /* trainer, slot, item= */
    NITRO_PORT_EVENT_HOTKEY,        /* button, with_b */
    NITRO_PORT_EVENT_HOUR,          /* hour= */
    NITRO_PORT_EVENT_WEATHER,       /* map, weather= */
    NITRO_PORT_EVENT_BADGE_CHECK,   /* badge, has= */
    NITRO_PORT_EVENT_COINS_WON,     /* amount= */
    NITRO_PORT_EVENT_BERRY_GROWTH,  /* percent= */
    NITRO_PORT_EVENT_SAFARI_BALLS,  /* balls= */
    NITRO_PORT_EVENT_ROAMER,        /* species, here= */
    NITRO_PORT_EVENT_SWARM,         /* choices, choice= */
    NITRO_PORT_EVENT_STARTER,       /* slot, species= */
    NITRO_PORT_EVENT_TRAINER_SEES,  /* trainer, beaten, battle= */
    NITRO_PORT_EVENT_COUNT,
} NitroPortCheatEvent;

/* Returns 1 when a script listens to `event`. Ask this before working out
 * values that cost something. */
int NitroPort_CheatListens(NitroPortCheatEvent event);

/* Raises `event` with its `count` values and writes the answers back into them.
 * Every answer has been checked against its range. A script that fails leaves
 * them alone. Returns 1 when a value changed. Game thread only. */
int NitroPort_CheatEvent(NitroPortCheatEvent event, int *values, int count);

/*
 * While paused, every switch is off and no event is raised. The games pause
 * for link, Battle Frontier and recorded battles, which must play out the same
 * on both sides or every time.
 */
void NitroPort_CheatPause(int paused);
int NitroPort_CheatsPaused(void);

/*
 * One function for each event, for the games to call. Asks take the game's
 * answer and return the one to use. Party slots count from 0 here and from 1
 * in scripts. Flags are 0 or 1.
 */

/* The ways to meet a wild Pokemon, as both games number them. */
enum {
    NITRO_PORT_METHOD_GRASS,
    NITRO_PORT_METHOD_SURF,
    NITRO_PORT_METHOD_FISHING,
    NITRO_PORT_METHOD_ROCK_SMASH,
    NITRO_PORT_METHOD_HEADBUTT,
};

/* Whose Pokemon it is. */
enum {
    NITRO_PORT_SIDE_PLAYER,
    NITRO_PORT_SIDE_FOE,
    NITRO_PORT_SIDE_ALLY,
};

int NitroPort_AskRepel(int active);
void NitroPort_TellRepelEnd(void);
void NitroPort_AskWildPick(int *species, int *level, int area, int method);
/* Returns 1 when `*personality` was replaced to make the Pokemon shiny or not,
 * or of another nature. Its gender and Ability stay. The caller must then
 * build the Pokemon again. */
int NitroPort_AskWildMade(int species, int level, unsigned int trainer_id,
                          unsigned int *personality);
void NitroPort_TellWildBattle(int area, int species, int level, int shiny, int catchable);
/* Returns 1 when `*species` or `*level` changed. */
int NitroPort_AskTrainerMon(int trainer, int ally, int slot, int count, int *species, int *level);
int NitroPort_AskExp(int slot, int level, int fought, int full, int amount);
void NitroPort_TellFainted(int side, int slot, int species);
int NitroPort_AskItemRefused(int item);
int NitroPort_AskBallRefused(int item, int species, int shiny);
int NitroPort_AskShakes(int item, int species, int shiny, int shakes);
int NitroPort_AskNicknameRequired(int species);
void NitroPort_TellBattleEnd(int result, int wild);
int NitroPort_AskItemKept(int item, int count, int teaching);
/* `level` is the one it would reach. `slot` is -1 at the Day Care. */
int NitroPort_AskLevelUp(int slot, int species, int level);
void NitroPort_AskGift(int *species, int *level, int egg);
/* `warp` is 0 when the player walked over the edge from a neighbouring map.
 * During a warp the game keeps no one from the party on screen, so that is when
 * scripts may box a Pokemon. */
void NitroPort_TellMapEnter(int map, int area, int warp);
/* Whether a warp is being told about right now. */
int NitroPort_CheatInWarp(void);
void NitroPort_TellBlackout(void);

/* `trainer` is 0 in a wild battle. */
void NitroPort_TellBattleStart(int wild, int trainer, int is_double);
/* The first turn is 1. */
void NitroPort_TellTurnStart(int turn);
/* `side` attacks `target`. The chance is out of 100 and may be above it. */
int NitroPort_AskAccuracy(int side, int target, int move, int chance);
int NitroPort_AskCritical(int side, int target, int move, int critical);
/* `species` and `hp` are the target's. The amount is above 0 and stays so. */
int NitroPort_AskDamage(int side, int target, int move, int species, int hp, int critical,
                        int amount);
int NitroPort_AskPpSpend(int side, int move, int amount);
int NitroPort_AskEscape(int escapes);
/* The highest level at which a traded Pokemon always obeys. */
int NitroPort_AskObeyLimit(int level, int limit);
int NitroPort_AskPrizeMoney(int won, int amount);
int NitroPort_AskEvGain(int slot, int stat, int amount);
int NitroPort_AskFriendship(int species, int current, int amount);
int NitroPort_AskEncounter(int method, int rate, int met);
int NitroPort_AskBite(int bites);
void NitroPort_TellStep(int map, int x, int y);
/* Whether `steps` walked complete an Egg cycle that is `length` steps long. */
int NitroPort_AskEggCycleDone(int steps, int length);
/* Never 0: the games divide by it. */
int NitroPort_AskShopPrice(int item, int price);

/* Where a new Pokemon comes from. */
enum {
    NITRO_PORT_ORIGIN_WILD,
    NITRO_PORT_ORIGIN_GIFT,
    NITRO_PORT_ORIGIN_EGG,
    NITRO_PORT_ORIGIN_TRAINER,
};

enum {
    NITRO_PORT_STATUS_SLEEP,
    NITRO_PORT_STATUS_POISON,
    NITRO_PORT_STATUS_BURN,
    NITRO_PORT_STATUS_FREEZE,
    NITRO_PORT_STATUS_PARALYSIS,
    NITRO_PORT_STATUS_BAD_POISON,
};

enum {
    NITRO_PORT_WEATHER_CLEAR,
    NITRO_PORT_WEATHER_RAIN,
    NITRO_PORT_WEATHER_SNOW,
    NITRO_PORT_WEATHER_HAIL,
    NITRO_PORT_WEATHER_SANDSTORM,
    NITRO_PORT_WEATHER_FOG,
};

enum {
    NITRO_PORT_BUTTON_L,
    NITRO_PORT_BUTTON_R,
    NITRO_PORT_BUTTON_SELECT,
};

/* Returns the species it turns into, 0 for none. `item` is 0 when it is about a
 * level. The games never ask about trades. */
int NitroPort_AskEvolution(int species, int level, int held, int item, int into);
/* One line of a species' list of moves by level. */
void NitroPort_AskLearnMove(int species, int form, int *level, int *move);
/* `number` counts from 1, HMs on their own. */
int NitroPort_AskTm(int species, int form, int number, int hm, int can);

/* What scripts may change in a Pokemon that has just been made. */
typedef struct {
    int origin, species, level;
    unsigned int trainer_id, personality;
    int gender_ratio; /* the species' own */
    int iv[6];        /* in the order of `stat` in scripts */
} NitroPortNewMon;

/* Returns 1 when `iv` or `personality` changed. The caller must then put them
 * in, with the Ability and stats that follow. The gender stays. */
int NitroPort_AskPokemonMade(NitroPortNewMon *mon);
/* `trainer` is 0 for all but trainers'. Returns 1 when something changed. Then
 * the moves are without gaps, and there is at least one. */
int NitroPort_AskMoveset(int origin, int trainer, int species, int level, int moves[4], int *item);

/* `place` is the same every time for the same item. The games leave out key
 * items, HMs and the rest that the story needs. */
void NitroPort_AskItemFound(int place, int hidden, int *item, int *count);
void NitroPort_AskItemGiven(int place, int *item, int *count);
/* What a wild Pokemon holds, 0 for nothing. */
int NitroPort_AskHeldItem(int species, int level, int item);

int NitroPort_AskEffectChance(int side, int target, int move, int chance);
/* `already` is how many of the target's party have it. */
int NitroPort_AskStatusRefused(int side, int target, int move, int status, int already);

/* A type chart as both games keep it: rows of attacker, defender and ten times
 * the factor, neutral pairs left out, with the Ghost rows after a marker row
 * that Foresight stops at. */
#define NITRO_PORT_CHART_ROWS 330

/* Copies the game's chart with the scripts' changes. Returns `from` when there
 * are none, otherwise its own copy, which stays until the next call. */
const unsigned char (*NitroPort_AskTypeChart(const unsigned char (*from)[3]))[3];

/* These change a record the game has just read from its files. The games read
 * them all the time, so scripts are asked once and the answer is kept. `entry`
 * is the number in the file: the species, or above them one for each other
 * form. */

/* Which generation's record tables a game uses. Gen IV is the default, so
 * existing callers keep their layouts without opting in. */
typedef enum {
    NITRO_PORT_CHEAT_LAYOUT_GEN4 = 0,
    NITRO_PORT_CHEAT_LAYOUT_GEN5,
} NitroPortCheatLayout;

/* Sizes from the games' own records: Gen IV MoveTbl/BASE_STATS and Gen V
 * WazaData/PersonalData. */
#define NITRO_PORT_MOVE_BYTES_GEN4 16
#define NITRO_PORT_MOVE_BYTES_GEN5 36
#define NITRO_PORT_SPECIES_BYTES_GEN4 44
#define NITRO_PORT_SPECIES_BYTES_GEN5 60
/* For a caller that has no byte bound on its learnset: keep the end-mark walk. */
#define NITRO_PORT_LEARNSET_UNBOUNDED 0

/* Size and layout variants. `record_bytes` is the size of one record and
 * `list_bytes` is the size of `list` in bytes, or NITRO_PORT_LEARNSET_UNBOUNDED.
 * A record smaller than the layout, an odd learnset size for paired Gen V
 * entries, or an unknown layout is refused without touching the buffer. */
void NitroPort_EditSpeciesLayout(int entry, void *record, size_t record_bytes,
                                 NitroPortCheatLayout layout);
void NitroPort_EditMoveLayout(int move, void *record, size_t record_bytes,
                              NitroPortCheatLayout layout);
void NitroPort_EditMovesLayout(void *records, int count, size_t record_bytes,
                               NitroPortCheatLayout layout);
void NitroPort_EditLearnsetLayout(int species, int form, unsigned short *list, size_t list_bytes,
                                  NitroPortCheatLayout layout);

/* Default arguments in C: the short forms keep Gen IV and its 16- and
 * 44-byte records, so current callers are bit-identical. */
#define NITRO_PORT_ARG4_(_1, _2, _3, _4, NAME, ...) NAME
#define NITRO_PORT_ARG5_(_1, _2, _3, _4, _5, NAME, ...) NAME
#define NITRO_PORT_EDIT_MOVE_GEN4(move, record)                                                    \
    NitroPort_EditMoveLayout((move), (record), NITRO_PORT_MOVE_BYTES_GEN4,                         \
                             NITRO_PORT_CHEAT_LAYOUT_GEN4)
#define NITRO_PORT_EDIT_MOVE_TAGGED(move, record, bytes, layout)                                   \
    NitroPort_EditMoveLayout((move), (record), (bytes), (layout))
#define NitroPort_EditMove(...)                                                                    \
    NITRO_PORT_ARG4_(__VA_ARGS__, NITRO_PORT_EDIT_MOVE_TAGGED, NITRO_PORT_EDIT_MOVE_GEN4,          \
                     NITRO_PORT_EDIT_MOVE_GEN4, _)                                                 \
    (__VA_ARGS__)
#define NITRO_PORT_EDIT_SPECIES_GEN4(entry, record)                                                \
    NitroPort_EditSpeciesLayout((entry), (record), NITRO_PORT_SPECIES_BYTES_GEN4,                  \
                                NITRO_PORT_CHEAT_LAYOUT_GEN4)
#define NITRO_PORT_EDIT_SPECIES_TAGGED(entry, record, bytes, layout)                               \
    NitroPort_EditSpeciesLayout((entry), (record), (bytes), (layout))
#define NitroPort_EditSpecies(...)                                                                 \
    NITRO_PORT_ARG4_(__VA_ARGS__, NITRO_PORT_EDIT_SPECIES_TAGGED, NITRO_PORT_EDIT_SPECIES_GEN4,    \
                     NITRO_PORT_EDIT_SPECIES_GEN4, _)                                              \
    (__VA_ARGS__)
#define NITRO_PORT_EDIT_MOVES_GEN4(records, count)                                                 \
    NitroPort_EditMovesLayout((records), (count), NITRO_PORT_MOVE_BYTES_GEN4,                      \
                              NITRO_PORT_CHEAT_LAYOUT_GEN4)
#define NITRO_PORT_EDIT_MOVES_TAGGED(records, count, bytes, layout)                                \
    NitroPort_EditMovesLayout((records), (count), (bytes), (layout))
#define NitroPort_EditMoves(...)                                                                   \
    NITRO_PORT_ARG4_(__VA_ARGS__, NITRO_PORT_EDIT_MOVES_TAGGED, NITRO_PORT_EDIT_MOVES_GEN4,        \
                     NITRO_PORT_EDIT_MOVES_GEN4, _)                                                \
    (__VA_ARGS__)
#define NITRO_PORT_EDIT_LEARNSET_GEN4(species, form, list)                                         \
    NitroPort_EditLearnsetLayout((species), (form), (list), NITRO_PORT_LEARNSET_UNBOUNDED,         \
                                 NITRO_PORT_CHEAT_LAYOUT_GEN4)
#define NITRO_PORT_EDIT_LEARNSET_TAGGED(species, form, list, bytes, layout)                        \
    NitroPort_EditLearnsetLayout((species), (form), (list), (bytes), (layout))
#define NitroPort_EditLearnset(...)                                                                \
    NITRO_PORT_ARG5_(__VA_ARGS__, NITRO_PORT_EDIT_LEARNSET_TAGGED, NITRO_PORT_EDIT_LEARNSET_GEN4,  \
                     NITRO_PORT_EDIT_LEARNSET_GEN4, _, _)                                          \
    (__VA_ARGS__)

void NitroPort_TellSwitchIn(int side, int slot, int species, int level, int hp);
/* The lowest three bits of the games' AI flags. The rest stays. */
unsigned int NitroPort_AskTrainerAi(int trainer, int side, unsigned int flags);
int NitroPort_AskTrainerItem(int trainer, int slot, int item);

/* Call each frame the field takes buttons, with a DS key mask. Returns 1 when a
 * script heard it. */
int NitroPort_TellKeys(unsigned int pressed, unsigned int held);
/* For what the hour decides, never for the clock itself. Kept for the hour. */
int NitroPort_AskHour(int hour);
/* The games number their weather differently, so they translate. */
int NitroPort_AskWeather(int map, int weather);
/* `badge` counts from 1. Only for moves in the field. */
int NitroPort_AskBadge(int badge, int has);
int NitroPort_AskCoinsWon(int amount);
/* Out of 100. */
int NitroPort_AskBerryGrowth(void);
int NitroPort_AskSafariBalls(int balls);
/* Whether a roaming Pokemon goes to the player's map. */
int NitroPort_AskRoamerHere(int species);
/* `choice` counts from 0. */
int NitroPort_AskSwarm(int choices, int choice);
/* `slot` counts from 0. */
int NitroPort_AskStarter(int slot, int species);
int NitroPort_AskTrainerSees(int trainer, int beaten, int battle);

/*
 * Written by each game for its own hooks.
 */

/* Lets scripts change a Pokemon that is finished but not yet handed out: its
 * IVs, nature, Ability, moves and item. */
void NitroPort_GameMonMade(void *mon, int origin, int trainer);
/* Lets scripts change what a field script is about to give. */
void NitroPort_GameSwapItem(void *field_system, unsigned short *item, unsigned short *count);
/* Lets scripts change a map's weather, in the game's own numbers. */
int NitroPort_GameWeather(int map, int weather);

/* The scripts were started again: forget their earlier answers. */
void NitroPort_CheatForget(void);

/*
 * The Repel prompt. The games note each Repel used and, when one ends, ask
 * which to offer: the same kind if any are left, otherwise the next the player
 * has. RepelToOffer returns 0 for none, or when the switch is off.
 */
void NitroPort_NoteRepelUsed(int item);
int NitroPort_RepelToOffer(void);

/* The longest text the port's own prompts show, with its end mark. */
#define NITRO_PORT_TEXT_MAX 96

/* What the prompt says when it offers `item`, in the games' letter codes. */
void NitroPort_RepelPromptText(int item, unsigned short out[NITRO_PORT_TEXT_MAX]);
/* "Use another NAME?" for the party screen. `name` is in the games' letters. */
void NitroPort_UseAnotherText(const unsigned short *name, unsigned short out[NITRO_PORT_TEXT_MAX]);

/* Turns ASCII into the games' letter codes. "\n" starts a line, a letter the
 * games lack becomes "?", and text that does not fit is cut. `size` counts the
 * end mark and is at least 1. */
void NitroPort_EncodeText(const char *text, unsigned short *out, int size);
/* The other way, with "?" for what ASCII doesn't have and the accents left out.
 * `text` ends with the games' end mark. `size` is at least 1. */
void NitroPort_DecodeText(const unsigned short *text, char *out, int size);

/* A scene is running. Called once in each frame of the game for as long as it
 * does. */
void NitroPort_SceneRuns(void);

/*
 * What a script asked for that has to wait until the player stands still and
 * can act. The games ask in every frame like that. Each answer is given once.
 */
int NitroPort_TakeSaveRequest(void); /* 1 to save the game */
int NitroPort_TakeItemRequest(void); /* an item to use, or 0 */

/* Does what was asked for, once in every frame the player has control. Returns
 * what the games' own item button does: 1 when the frame's input is used up. */
int NitroPort_GameFieldRequests(void *field_system);

/* The player walked through a wall. From then on GameMaySave says no where they
 * could not leave again without the cheat. */
void NitroPort_GameWentThroughWall(void);
int NitroPort_GameMaySave(void *field_system);

/* ------------------------------------------------------------ battle info */

/* SELECT was pressed while the game asks what `battler` will do. Shows the next
 * page, or the question again after the last. `page` starts at 0. */
void NitroPort_GameBattleInfo(void *battle_system, int battler, int party_slot,
                              unsigned char *page);

enum {
    NITRO_PORT_BATTLE_CLEAR,
    NITRO_PORT_BATTLE_RAIN,
    NITRO_PORT_BATTLE_SUN,
    NITRO_PORT_BATTLE_HAIL,
    NITRO_PORT_BATTLE_SANDSTORM,
    NITRO_PORT_BATTLE_FOG,
};

#define NITRO_PORT_STAGES 7

typedef struct {
    int side;                      /* NITRO_PORT_SIDE_ */
    int stages[NITRO_PORT_STAGES]; /* -6 to 6: Attack, Defense, Speed, Sp. Atk,
                                    * Sp. Def, accuracy, evasion */
} NitroPortBattler;

/* Turns left, or 0. */
typedef struct {
    int reflect, light_screen, safeguard, mist, tailwind;
    int spikes, toxic_spikes; /* layers */
    int stealth_rock;
} NitroPortBattleSide;

typedef struct {
    NitroPortBattler battlers[4];
    int battler_count;
    int weather;       /* NITRO_PORT_BATTLE_ */
    int weather_turns; /* 0 when it has no end */
    int trick_room, gravity;
    NitroPortBattleSide sides[2]; /* the player's, the foe's */
} NitroPortBattleFacts;

/* The text of a page, from 0, in the games' letters and at most two lines.
 * Returns 0 after the last page. */
int NitroPort_BattleInfoPage(const NitroPortBattleFacts *facts, int page, unsigned short *out,
                             int size);

/*
 * What scripts keep between sessions follows the save. The games call these
 * with the player's trainer ID and the counter and checksum of the save's main
 * part: Save just before that part is written, Load once it has been read, and
 * New when a new game starts instead.
 */
void NitroPort_CheatStateSave(unsigned int trainer, unsigned int counter, unsigned int checksum);
void NitroPort_CheatStateLoad(unsigned int trainer, unsigned int counter, unsigned int checksum);
void NitroPort_CheatStateNew(void);

/*
 * What the engine asks the games. Each port defines these in src/game. They are
 * only called on the game thread, from inside an event.
 */
typedef struct {
    unsigned int personality;
    int species;
    int level;
    int hp;
    int max_hp;
    int item;
    int shiny;
    int egg;
} NitroPortCheatMon;

int NitroPort_GamePartyCount(void);
/* `slot` is below the count. Returns 0 for a damaged Pokemon. */
int NitroPort_GamePartyMon(int slot, NitroPortCheatMon *mon);
/* Moves a Pokemon to the PC. Returns 0 and changes nothing when it can't: no
 * warp is under way, the party is in use somewhere like the Safari Zone or the
 * Battle Frontier, the boxes are full, it holds mail, or no other Pokemon would
 * be left to fight. */
int NitroPort_GameBoxMon(int slot);
/* 0 for an item the game does not have. */
int NitroPort_GameItemCount(int item);
int NitroPort_GameHasBall(void);
/* Returns 0 and adds nothing when they don't all fit. */
int NitroPort_GameAddItem(int item, int count);
int NitroPort_GameMoney(void);
/* Stops at the most the player can have. */
void NitroPort_GameAddMoney(int amount);
void NitroPort_GameHealParty(void);
int NitroPort_GameRepelSteps(void);
/* 0 to 250. Setting 0 ends a Repel without telling the player. */
void NitroPort_GameSetRepelSteps(int steps);
int NitroPort_GameBadges(void);
/* Asks the player whether to use `item`, a Repel, and uses it on a yes. The
 * step that ended the last one calls this with its FieldSystem. */
void NitroPort_GameAskRepel(void *field_system, int item);
/* The party screen's item has worked and its message was read. Asks whether to
 * use another if any are left; a yes goes back to choosing a Pokemon. Returns
 * the screen's next state, which is `leave` when there is nothing to ask. */
int NitroPort_GameUseAnother(void *party_menu, int leave);
/* The name of an area, as in wild_pick, in the games' letters. */
void NitroPort_GameAreaName(int area, unsigned short *out, int size);
/* The first species of its family, or itself. */
int NitroPort_GameFirstStage(int species);

#ifdef __cplusplus
}
#endif

#endif
