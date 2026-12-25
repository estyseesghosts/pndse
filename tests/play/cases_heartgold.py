"""HeartGold cases. Maps and leaders come from sav4hgss's scenes."""

from __future__ import annotations

import case
import play
import steps

_FAST = "fast-text"
_LEGAL = f"{_FAST} strip-illegal"
_NO_HMS = " ".join(f"drop-item {item}" for item in range(420, 428))
_REWIND = f"strip-illegal {_NO_HMS}"


def _winch(run: case.Run) -> None:
    """Shuts off the waterfall that Chuck trains under."""
    play.talk(run.game)


def whitney_again(run: case.Run) -> None:
    """Leaves Whitney crying, hears why, and goes back for the badge.

    The tile six steps south of her (z 11) is the gym's trigger: a
    girl speaks to the player there and the script sets the flag
    Whitney checks before handing over the badge. She is at z 5
    after the battle, so DOWN*3 stops short of it; six steps lands
    on it, and the script itself walks the player back north.
    """
    game = run.game
    play.walk(game, "DOWN*6")
    play.finish_talking(game)
    play.walk(game, "UP*6")
    play.talk(game)


# A scene also takes a badge back, so a team can come from a later save.
# (save, scene, map, x, z below the leader, party slot to lead with)
_JOHTO = (
    ("falkner", "hg-master-1", "gym-01-zephyr-before", 135, 15, 5, 1),
    ("bugsy", "hg-master-1", "gym-02-hive-before", 180, 9, 6, 1),
    ("whitney", "hg-master-4", "gym-03-plain-before", 137, 13, 5, 4),
    ("morty", "hg-master-7", "gym-04-fog-before", 80, 10, 9, 3),
    ("jasmine", "hg-master-5", "gym-06-mineral-before", 138, 6, 6, 3),
    ("pryce", "hg-master-7", "gym-07-glacier-before", 140, 7, 5, 0),
)
_KANTO = (
    ("brock", "gym-09-boulder-before", 473, 7, 5, 8),
    ("misty", "gym-10-cascade-before", 427, 10, 2, 9),
    ("surge", "gym-11-thunder-before", 365, 6, 5, 10),
    ("erika", "gym-12-rainbow-before", 395, 7, 4, 11),
    ("janine", "gym-13-soul-before", 480, 7, 17, 12),
    ("sabrina", "gym-14-marsh-before", 410, 15, 14, 13),
    ("blaine", "gym-15-volcano-before", 457, 13, 13, 14),
    ("blue", "gym-16-earth-before", 496, 5, 5, 15),
)
# Raichu leads after strip-illegal; 1 is Typhlosion, 2 Lapras.
_LEADS = {"brock": 2, "erika": 1, "janine": 1, "blaine": 2, "blue": 3}
_PLANS = {
    "blue": {"Typhlosion": ("Flamethrower", "ShadowClaw", "LavaPlume")},
}
_LEAGUE = (
    ("will", "e4-will", 301, 6, 21),
    ("koga", "e4-koga", 302, 6, 21),
    ("bruno", "e4-bruno", 303, 6, 21),
    ("karen", "e4-karen", 304, 6, 21),
)
_ROUTE_29 = (33, 606, 394, 0)

case.add("hg/new-game", None, steps.new_game)
case.add("hg/reload", case.Start("hg-master-2", edits=_FAST), steps.reload)
case.add("hg/reload-egg-and-box", case.Start("hg-master-3", edits=_FAST),
         steps.reload)
case.add("hg/nurse", case.Start("hg-master-5", edits=f"{_FAST} tire",
                                place=(81, 8, 13, 0)), steps.heal)
case.add("hg/wild-win", case.Start("hg-master-3", edits=_FAST,
                                   place=_ROUTE_29), steps.wild_win)
case.add("hg/wild-run", case.Start("hg-master-3", edits=_FAST,
                                   place=_ROUTE_29), steps.wild_run)
case.add("hg/catch-to-box", case.Start("hg-master-5", edits=_FAST,
                                       place=_ROUTE_29), steps.catch)
case.add("hg/catch-to-party", case.Start("hg-master-1", edits=_FAST,
                                         place=_ROUTE_29), steps.catch)
case.add("hg/blackout", case.Start("hg-ash-0", "gym-08-rising-before",
                                   edits=_FAST, place=(141, 12, 4, 0)),
         steps.lose)
for _bit, (_name, _save, _scene, _map, _x, _z, _lead) in enumerate(_JOHTO):
    case.add(f"hg/gym-{_name}",
             case.Start(_save, _scene, _NO_HMS,
                        edits=f"{_FAST} lead {_lead}",
                        place=(_map, _x, _z, 0)),
             steps.trainer(
                 badge=_bit if _bit < 4 else _bit + 1,
                 then=whitney_again if _name == "whitney" else None))
case.add("hg/gym-chuck",
         case.Start("hg-master-4", "gym-05-storm-before", "",
                    tuple(f"FLAG_TRAINER_BLACK_BELT_{name}"
                          for name in ("YOSHI", "LAO", "NOB", "LUNG")),
                    f"{_FAST} lead 5", (139, 10, 3, 0)),
         steps.trainer(badge=4, before=_winch, first=(
             "DOWN*1 LEFT*4 DOWN*2 LEFT*2 DOWN*2 RIGHT*6 DOWN*2 LEFT*3 "
             "DOWN*2 RIGHT*6 UP*1")))
# Clair keeps the badge back until the Dragon's Den.
case.add("hg/gym-clair",
         case.Start("hg-master-16", "gym-08-rising-before", _REWIND,
                    edits=f"{_FAST} lead 2", place=(141, 12, 4, 0)),
         steps.trainer())
for _name, _scene, _map, _x, _z, _bit in _KANTO:
    case.add(f"hg/gym-{_name}",
             case.Start("hg-master-16", _scene, _REWIND,
                        edits=f"{_LEGAL} lead {_LEADS.get(_name, 0)}",
                        place=(_map, _x, _z, 0)),
             steps.trainer(badge=_bit, plan=_PLANS.get(_name)))
for _name, _scene, _map, _x, _z in _LEAGUE:
    case.add(f"hg/league-{_name}",
             case.Start("hg-master-16", _scene, _REWIND, edits=_LEGAL,
                        place=(_map, _x, _z, 0)), steps.trainer(walk_up=True))
case.add("hg/champion-lance",
         case.Start("hg-master-16", "e4-lance", _REWIND,
                    edits=f"{_LEGAL} lead 2", place=(305, 6, 27, 0)),
         steps.champion())
