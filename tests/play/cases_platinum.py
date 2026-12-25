"""Platinum cases. Maps and leaders come from the game's event files."""

from __future__ import annotations

import battle
import case
import console
import play
import steps

_FAST = "fast-text"
_BOLLARDS = 668  # FLAG_HIDE_HEARTHOME_CITY_GYM_BOLLARDS
# Lucky has six badges, so a gym before that gives its badge back first.
_EARLY = (
    ("roark", 47, 5, 4, 0), ("gardenia", 67, 11, 4, 1),
    ("maylene", 133, 12, 5, 2), ("wake", 122, 13, 5, 3),
    ("fantina", 91, 4, 11, 4), ("byron", 35, 16, 4, 5),
)
_LATE = (("candice", 167, 11, 4, 6), ("volkner", 156, 11, 4, 7))
# Lucas has been through already. Walking into the League clears who has lost
# (FLAG_DEFEATED_*, 176 to 179) and shuts the exits (646 to 649).
# Without FLAG_ARRESTED_CHARON_STARK_MOUNTAIN (214) they use their first
# teams, the ones most players meet.
_LEAGUE_FLAGS = " ".join(
    f"flag {flag} 0" for flag in (*range(176, 180), 214, *range(646, 650)))
_TEAM = (f"{_FAST} strip-illegal withdraw Roserade "
         f"withdraw Electabuzz")
_LEAGUE = (
    ("aaron", 177, 8, 10), ("bertha", 179, 8, 10), ("flint", 181, 8, 10),
    ("lucian", 183, 8, 10),
)
_PLANS = {
    "lucian": {"Infernape": ("ShadowClaw", "Flamethrower")},
}
_ROUTE_202 = (344, 163, 806, 0)

case.add("pt/new-game", None, steps.new_game)
case.add("pt/reload", case.Start("pt-lucky-6", edits=_FAST), steps.reload)
case.add("pt/nurse", case.Start("pt-lucky-6", edits=f"{_FAST} tire",
                                place=(6, 8, 6, 0)), steps.heal)
case.add("pt/wild-win", case.Start("pt-lucky-6", edits=_FAST,
                                   place=_ROUTE_202), steps.wild_win)
case.add("pt/wild-run", case.Start("pt-lucky-6", edits=_FAST,
                                   place=_ROUTE_202), steps.wild_run)
case.add("pt/catch-to-box", case.Start("pt-lucky-6", edits=_FAST,
                                       place=_ROUTE_202), steps.catch)
case.add("pt/catch-to-party",
         case.Start("pt-lucas-8", edits=f"{_FAST} strip-illegal",
                    place=_ROUTE_202), steps.catch)
case.add("pt/blackout", case.Start("pt-lucky-6", edits=f"{_FAST} lead 2",
                                   place=(167, 11, 4, 0)), steps.lose)
# Byron stands on the top floor. The route rides the lifts from the
# door (16, 26) up to (16, 4); gym trainers on the way are already
# beaten, as a returning player would leave them. Their flags are
# TRAINER_DEFEATED_FLAGS_START (1360 in vars_flags.txt) plus the
# trainer id in trainers.txt: David 232, Jackson 256, Gary 257,
# Cesar 279, Breanna 283, Ricky 314, Gerardo 367.
_BYRON_FLAGS = " ".join(
    f"flag {flag} 1" for flag in (1592, 1616, 1617, 1639, 1643, 1674, 1727))
_BYRON_ROUTE = (
    "UP*7 LEFT*8 UP*3 RIGHT*10 UP*2 RIGHT*2 UP*1 RIGHT*4 DOWN*2 "
    "RIGHT*5 DOWN*11 LEFT*3 UP*1 LEFT*4 UP*3 LEFT*6 UP*1 LEFT*7 "
    "DOWN*5 RIGHT*3 UP*2 LEFT*3 UP*9 RIGHT*2 UP*8 RIGHT*13 DOWN*2 "
    "RIGHT*2 DOWN*12 RIGHT*3 UP*14 LEFT*3 DOWN*1 LEFT*3 DOWN*4 "
    "RIGHT*2 LEFT*9 UP*5")
def _byron(run: case.Run) -> None:
    """Rides the Canalave lifts to Byron and beats him for badge 5.

    A lift ride eats any held direction, and a worn-off Repel stops
    the player mid-route, so walk one tile at a time: let the
    message go, step, then wait for the picture to settle (the
    ride) before stepping again.
    """
    game = run.game
    play.continue_game(game)

    def dismiss() -> None:
        """Presses B until no message is up."""
        start = game.frame
        while not play.is_free(game):
            if game.frame - start > 3000:
                game.shot("still-talking")
                raise console.PlayError("a message would not end")
            game.tap("B", 20)

    for leg in _BYRON_ROUTE.split():
        key, count = leg.split("*")
        for _ in range(int(count)):
            dismiss()
            play.walk(game, f"{key}*1")
            first = game.picture(top=True)
            for _try in range(40):
                game.run(15)
                if game.picture(top=True).tobytes() == first.tobytes():
                    break
                first = game.picture(top=True)
    dismiss()
    play.finish_talking(game)
    game.until_screen("battle", 4000, ["A"])
    team = battle.fight(game, run.before["party"], steps.PLAN)
    game.until_screen("field", 3000, ["B"])
    play.finish_talking(game)
    game.shot("after")
    play.save(game)
    after = run.report()
    case.check(after["money"] > run.before["money"],
               f"lost after {team.turns} turns and {team.faints} faints")
    case.check(sum(p["exp"] for p in after["party"])
               > sum(p["exp"] for p in run.before["party"]),
               "nobody gained experience")
    case.check(bool(after["badge_bits"] >> 5 & 1),
               f"won without badge 5: {after['badge_bits']:#x}")


for _name, _map, _x, _z, _bit in _EARLY:
    if _name == "byron":
        case.add("pt/gym-byron",
                 case.Start("pt-lucky-6",
                            edits=(f"{_FAST} clear-badge 5 "
                                   f"flag {_BOLLARDS} 1 {_BYRON_FLAGS}"),
                            place=(35, 16, 26, 0)),
                 _byron)
        continue
    case.add(f"pt/gym-{_name}",
             case.Start("pt-lucky-6",
                        # Fantina's bollards stand until she has lost.
                        edits=(f"{_FAST} clear-badge {_bit} "
                               f"flag {_BOLLARDS} {int(_bit != 4)}"),
                        place=(_map, _x, _z, 0)), steps.trainer(badge=_bit))
for _name, _map, _x, _z, _bit in _LATE:
    case.add(f"pt/gym-{_name}",
             case.Start("pt-lucas-8",
                        edits=f"{_FAST} strip-illegal clear-badge {_bit}",
                        place=(_map, _x, _z, 0)), steps.trainer(badge=_bit))
for _name, _map, _x, _z in _LEAGUE:
    case.add(f"pt/league-{_name}",
             case.Start("pt-lucas-8",
                        edits=f"{_TEAM} {_LEAGUE_FLAGS}",
                        place=(_map, _x, _z, 0)), steps.trainer(
                 walk_up=True, plan=_PLANS.get(_name)))
_CYNTHIA_FLAGS = " ".join(
    f"flag {flag} 0" for flag in (*range(176, 180), 214, *range(646, 650)))
def _cynthia(run: case.Run) -> None:
    """Beats Cynthia, healing like a player with a full bag would."""
    game = run.game
    play.continue_game(game)
    before = game.save_path.read_bytes()
    game.until_screen("battle", 4000, ["UP", "UP", "A"])
    team = battle.fight(game, run.before["party"],
                        {**steps.PLAN,
                         "Infernape": ("ShadowClaw", "Flamethrower"),
                         "Azumarill": ("IceBeam", "Surf"),
                         "Kadabra": ("Psychic", "Psybeam")},
                        heal=True)
    # The hall walk is long, and this case has little frame budget
    # left after the fight, so press oftener than the shared play.
    game.until(lambda: "credits" in game.screens, "credits", 12000,
               ["A", "B"], 5)
    game.shot("credits")
    case.check(game.save_path.read_bytes() != before,
               f"the Hall of Fame saved nothing, after {team.turns} turns "
               f"and {team.heals} heals")


case.add("pt/champion-cynthia",
         case.Start("pt-lucas-8",
                    edits=(f"{_FAST} strip-illegal withdraw Kadabra "
                           f"{_CYNTHIA_FLAGS}"),
                    place=(185, 8, 17, 0)),
         _cynthia)



