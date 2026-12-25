"""The plays that both ports share. The case files give them their places."""

from __future__ import annotations

from collections.abc import Callable, Mapping, Sequence
import shutil

import battle
import case
import console
import lotus
import play

# What each party in saves.toml hits hardest with.
PLAN = {
    "Ampharos": ("ThunderPunch", "Discharge"),
    "Azumarill": ("Surf", "IceBeam"),
    "Cyndaquil": ("Ember",),
    "Dragonite": ("AquaTail", "WingAttack"),
    "Farfetchd": ("AerialAce", "Slash"),
    "Goldeen": ("Surf", "Peck"),
    "HoOh": ("SacredFire", "Extrasensory", "FireBlast"),
    "Illumise": ("SilverWind",),
    "Infernape": ("Flamethrower", "CloseCombat", "ShadowClaw"),
    "Kadabra": ("Psybeam", "Confusion"),
    "Lapras": ("Surf", "IceBeam", "HydroPump"),
    "Lucario": ("ForcePalm", "ShadowClaw"),
    "Machoke": ("Earthquake", "CrossChop", "Revenge", "KarateChop"),
    "Machop": ("KarateChop",),
    "Mantine": ("Surf", "BubbleBeam", "WingAttack"),
    "Persian": ("Return",),
    "Pichu": ("VoltTackle", "Thunder"),
    "Plusle": ("Thunderbolt",),
    "Quilava": ("FlameWheel", "FireBlast"),
    "Raichu": ("Thunderbolt", "Slam"),
    "Typhlosion": ("Flamethrower", "LavaPlume", "FlameWheel"),
    "Whiscash": ("Surf",),
}


def new_game(run: case.Run) -> None:
    """Plays from an empty card to the bedroom."""
    game = run.game
    play.to_menu(game)
    if game.port.folder == "kohjoh":
        game.until_screen("oakspeech", 600)
        game.run(120)
        game.touch(160, 190, 60)  # No info needed.
    start = game.frame
    while game.screen != "field":
        if game.frame - start > 25000:
            raise console.PlayError("the introduction never ended")
        if game.port.folder == "sinjoh" and "naming" not in game.screens:
            # He wants the button in the middle of a Poke Ball touched.
            game.touch(160, 122, 10)
            if game.frame - start < 1700:
                # The third choice is no info needed; the first two loop.
                # Any later, down would say no to the player's own looks.
                game.tap("DOWN", 10)
                game.tap("DOWN", 10)
        game.tap("A", 30)
    game.run(200)
    game.shot("bedroom")
    case.check("oakspeech" in game.screens, "the professor never spoke")


def reload(run: case.Run) -> None:
    """Saves, switches off, continues and saves again: nothing is lost."""
    game = run.game
    play.continue_game(game)
    play.save(game)
    first = run.report()
    game.reset()
    play.continue_game(game)
    game.shot("continued")
    play.save(game)
    second = run.report()
    for field in ("trainer", "map", "x", "y", "money", "badge_bits", "items",
                  "party", "boxed", "seen", "caught"):
        for name, report in (("first", first), ("second", second)):
            case.check(report[field] == run.before[field],
                       f"{field} was {run.before[field]} and is "
                       f"{report[field]} after the {name} save")
    case.check(second["seconds"] > run.before["seconds"],
               "the play time did not move")


def heal(run: case.Run) -> None:
    """Has the nurse heal a party at 1 HP."""
    play.continue_game(run.game)
    play.talk(run.game)
    play.save(run.game)
    after = run.report()
    for member in after["party"]:
        case.check(member["hp"] == member["max_hp"],
                   f"{member['name']} has {member['hp']}/{member['max_hp']}")
        case.check(member["egg"] or member["pp"][0] > 0,
                   f"{member['name']} got no PP back")


def trainer(badge: int | None = None, first: str = "",
            before: Callable[[case.Run], None] | None = None,
            then: Callable[[case.Run], None] | None = None,
            walk_up: bool = False,
            plan: Mapping[str, Sequence[str]] | None = None,
            ) -> Callable[[case.Run], None]:
    """Returns a play that beats whoever is in front.

    Args:
        badge: The badge bit the win gives, or None.
        first: A route to walk first.
        before: Something to do before that.
        then: Something to do once the winner can move again.
        walk_up: Whether to walk up from the door, talking on the way.
        plan: Moves to prefer over PLAN's.
    """
    def run_trainer(run: case.Run) -> None:
        game = run.game
        play.continue_game(game)
        if before:
            before(run)
        play.walk(game, first)
        game.until_screen("battle", 4000,
                          ["UP", "UP", "A"] if walk_up else ["A"])
        team = battle.fight(game, run.before["party"],
                            {**PLAN, **(plan or {})})
        game.until_screen("field", 3000, ["B"])
        play.finish_talking(game)
        if then:
            then(run)
        game.shot("after")
        play.save(game)
        after = run.report()
        case.check(after["money"] > run.before["money"],
                   f"lost after {team.turns} turns and {team.faints} faints")
        case.check(sum(p["exp"] for p in after["party"])
                   > sum(p["exp"] for p in run.before["party"]),
                   "nobody gained experience")
        if badge is not None:
            case.check(bool(after["badge_bits"] >> badge & 1),
                       f"won without badge {badge}: "
                       f"{after['badge_bits']:#x}")
    return run_trainer


def champion(plan: Mapping[str, Sequence[str]] | None = None,
             ) -> Callable[[case.Run], None]:
    """Returns a play that beats the champion and sees the credits.

    Args:
        plan: Moves to prefer over PLAN's.
    """
    def run_champion(run: case.Run) -> None:
        game = run.game
        play.continue_game(game)
        before = game.save_path.read_bytes()
        game.until_screen("battle", 4000, ["UP", "UP", "A"])
        team = battle.fight(game, run.before["party"],
                            {**PLAN, **(plan or {})})
        game.until(lambda: "credits" in game.screens, "credits", 12000,
                   ["A", "B"])
        game.shot("credits")
        case.check(game.save_path.read_bytes() != before,
                   f"the Hall of Fame saved nothing, after {team.turns} turns")
    return run_champion


def lose(run: case.Run) -> None:
    """Loses to a trainer and wakes up healed somewhere safe."""
    game = run.game
    play.continue_game(game)
    game.until_screen("battle", 4000, ["A"])
    battle.fight(game, run.before["party"], PLAN)
    game.until_screen("field", 3000, ["B"])
    play.finish_talking(game)
    game.shot("woke-up")
    play.save(game)
    after = run.report()
    case.check(after["money"] < run.before["money"], "it cost no money")
    case.check(after["map"] != run.before["map"], "still in the same place")
    case.check(all(p["hp"] == p["max_hp"] for p in after["party"]),
               "the party was not healed")


def wild_win(run: case.Run) -> None:
    """Meets something in the grass and beats it."""
    game = run.game
    play.continue_game(game)
    play.find_battle(game)
    battle.fight(game, run.before["party"], PLAN)
    play.finish_talking(game)
    play.save(game)
    after = run.report()
    case.check(after["party"][0]["exp"] > run.before["party"][0]["exp"],
               "no experience for the win")
    case.check(after["money"] == run.before["money"], "wild money")


def wild_run(run: case.Run) -> None:
    """Meets something in the grass and runs from it."""
    game = run.game
    play.continue_game(game)
    play.find_battle(game)
    battle.run_away(game)
    play.finish_talking(game)
    play.save(game)
    after = run.report()
    case.check([p["exp"] for p in after["party"]]
               == [p["exp"] for p in run.before["party"]],
               "running gave experience")


def catch(run: case.Run) -> None:
    """Catches something with a full party, so it goes to a box."""
    game = run.game
    play.continue_game(game)
    play.find_battle(game)
    thrown = battle.catch(game)
    game.until_screen("field", 3000, ["B"])
    play.finish_talking(game)
    play.save(game)
    after = run.report()
    full = len(run.before["party"]) == 6
    case.check(after["boxed"] == run.before["boxed"] + full,
               f"boxed {run.before['boxed']} -> {after['boxed']}")
    case.check(len(after["party"])
               == len(run.before["party"]) + (not full), "party size")
    balls = [sum(report["items"].get(str(i), 0) for i in range(1, 17))
             for report in (run.before, after)]
    case.check(balls[0] - balls[1] == thrown,
               f"{thrown} balls thrown, but {balls[0]} -> {balls[1]}")


def imported(run: case.Run) -> None:
    """Opens an emulator's save file as it is, and saves over it."""
    game = run.game
    original = game.save_path.read_bytes()
    play.continue_game(game)
    game.shot("field")
    play.save(game)
    after = run.report()
    for field in ("trainer", "badge_bits", "money", "party", "boxed"):
        case.check(after[field] == run.before[field], f"{field} changed")
    kept = game.save_path.with_name(game.save_path.name + ".orig")
    case.check(kept.exists() and kept.read_bytes() == original,
               "the original file was not kept as .orig")


def backup_copy(run: case.Run) -> None:
    """Continues from the older copy when the newer one is damaged."""
    game = run.game
    # The damaged newer copy makes the game show its corrupted-
    # save message before the menu: A dismisses it and loads the
    # older copy, so reach the field by pressing through prompts
    # rather than play.to_menu, whose START presses do nothing
    # while that message is up.
    for _ in range(120):
        if game.screen == "field":
            break
        game.tap("A", 30)
    game.shot("field")
    play.finish_talking(game)
    play.save(game)
    after = run.report()
    case.check(after["trainer"] == run.before["trainer"], "another trainer")
    case.check(bool(after["party"]), "the party is gone")


def unreadable(run: case.Run) -> None:
    """Leaves a ruined save untouched, as the port code promises.

    port_card.c rejects a file that is neither a 512 KiB raw
    image nor a container port_save_decode accepts: card startup
    fails, the log says the original was retained, and the file
    is never truncated or replaced with a blank save. So no menu
    is reachable; what can be checked is that after the game has
    had its chance to start, the right file still holds exactly
    the bytes that were put on the card. The log carries the
    rejection line either way, and the end picture shows whether
    the emulator itself stopped.
    """
    game = run.game
    original = game.save_path.read_bytes()
    folder = game.save_path.parent
    # A 512 KiB file is read by the card as a raw image (see
    # port_card.c), so garbage of that size reaches the game,
    # which finds no usable copy and shows a main menu with no
    # Continue; a file the importer rejects stops startup
    # outright, which the console reports as a crash. Either way
    # the port must not replace the file. Press only as far as
    # that menu: A there would choose New Game.
    try:
        for _ in range(40):
            if ("mainmenu" in game.screens
                    or "field" in game.screens
                    or "oakspeech" in game.screens):
                break
            game.tap("A", 60)
    except console.CrashError as error:
        # Refusing to start is fine only when the first complaint is that
        # the file was not readable and was kept.
        case.check("import failed" in str(error)
                   and "original retained" in str(error),
                   f"stopped for another reason: {error}")
    try:
        game.shot("menu")
    except lotus.LotusError:
        pass  # A stopped emulator has no picture to take.
    case.check(game.save_path.exists()
               and game.save_path.read_bytes() == original,
               "the ruined file was changed or replaced")
    case.check("field" not in game.screens
               and "oakspeech" not in game.screens,
               "the ruined save was accepted as playable")
    shutil.copyfile(game.save_path, folder / "seen.bin")
