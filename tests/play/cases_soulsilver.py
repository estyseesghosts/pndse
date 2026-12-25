"""SoulSilver cases: the same places as HeartGold, from SoulSilver saves."""

from __future__ import annotations

import case
import cases_heartgold
import steps

_FAST = "fast-text"
_ROUTE_29 = (33, 606, 394, 0)

case.add("ss/new-game", None, steps.new_game)
case.add("ss/reload", case.Start("ss-master-2", edits=_FAST), steps.reload)
# Cherrygrove's Centre: in Ecruteak, Bill would step in at two badges.
case.add("ss/nurse", case.Start("ss-master-2", edits=f"{_FAST} tire",
                                place=(69, 8, 13, 0)), steps.heal)
case.add("ss/wild-win", case.Start("ss-master-2", edits=_FAST,
                                   place=_ROUTE_29), steps.wild_win)
case.add("ss/wild-run", case.Start("ss-master-2", edits=_FAST,
                                   place=_ROUTE_29), steps.wild_run)
case.add("ss/catch", case.Start("ss-master-2", edits=_FAST,
                                place=_ROUTE_29), steps.catch)
# sav4hgss scenes refuse SoulSilver saves, so these take a badge back from
# a later save. The saves that are really at these gyms have teams that lose.
case.add("ss/gym-bugsy",
         case.Start("ss-master-4", edits=f"{_FAST} strip-illegal",
                    place=(180, 9, 6, 0), johto=0b0001,
                    clear_flags=("FLAG_HIDE_AZALEA_GYM_BUGSY",)),
         steps.trainer(badge=1))
case.add("ss/gym-whitney",
         case.Start("ss-master-4", edits=f"{_FAST} strip-illegal lead 1",
                    place=(137, 13, 5, 0), johto=0b0011,
                    # 0B7 is her script's note that she has been beaten.
                    clear_flags=("FLAG_HIDE_GOLDENROD_GYM_WHITNEY",
                                 "FLAG_UNK_0B7")),
         steps.trainer(badge=2, then=cases_heartgold.whitney_again))
case.add("ss/blackout",
         case.Start("ss-notkris-0", clear_flags=(
             "FLAG_HIDE_GOLDENROD_GYM_WHITNEY",), edits=_FAST,
                    place=(137, 13, 5, 0)), steps.lose)
