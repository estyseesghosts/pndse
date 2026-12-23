/* facts.h: what scripts can look up about the player: party, bag, families. */

#ifndef KJ_CHEATS_FACTS_H
#define KJ_CHEATS_FACTS_H

#include "cheats/lua_config.h"

/* Adds `party`, `bag`, `badges` and `first_stage` to the table on top of the stack. They
 * ask the game, so scripts may only use them inside handlers. */
void kj_facts_add(lua_State *L);

#endif
