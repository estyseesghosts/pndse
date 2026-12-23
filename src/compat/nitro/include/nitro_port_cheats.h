/*
 * nitro_port_cheats.h: what the patched games ask cheats about.
 *
 * The player turns cheats on in sdmc:/3ds/<port>/cheats/cheats.txt, read once
 * at startup by src/app/cheats.c. All are off without that file, and the game
 * then behaves as it always did.
 *
 * Switches are plain on/off answers, cheap enough to ask every frame. Events
 * run Lua, so the game must raise them at most a few times per step or battle
 * action. A cheat changes the answer the game gets, never a stored option.
 */

#ifndef NITRO_PORT_CHEATS_H_
#define NITRO_PORT_CHEATS_H_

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
int NitroPort_GameBadges(void);
/* The first species of its family, or itself. */
int NitroPort_GameFirstStage(int species);

#ifdef __cplusplus
}
#endif

#endif
