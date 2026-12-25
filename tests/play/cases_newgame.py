"""New-game cases: a fresh player starts, saves and reloads.

Case 1 (first-save) plays from an empty card to the first point
where the menu offers SAVE, checks the save, reloads and checks
again. The Mom scripts set FLAG_GOT_SAVE_BUTTON there:
scr_seq_0845_T20R0201.s in HeartGold/SoulSilver (the downstairs
coord script scr_seq_T20R0201_000 hands out bag, card and the
save button). Platinum offers SAVE as soon as the player can
move, so its first save is made in the bedroom.
"""

from __future__ import annotations

import battle
import case
import console
import play
import steps

# HeartGold/SoulSilver bedroom: stairs warp at (3, 4), entered by
# walking up from (3, 5). Downstairs Mom is at (6, 7); the front
# door warp is at (3, 10).
_HGSS_DOWNSTAIRS = "DOWN*5 RIGHT*3"
# Approaching Mom at (6, 7) from the west puts the player at (5, 7)
# facing east; the coord script fires on entry and talks anyway.
_HGSS_MOM_TALK = "LEFT*1"

# Platinum bedroom: stairs warp at (8, 4) on map 415. Downstairs
# on map 414 Mom is at (7, 8) and the front door warp is (6, 10).
_PT_DOWNSTAIRS = "DOWN*2 RIGHT*1"
_PT_MOM_TALK = "RIGHT*1"

_FIELDS = ("trainer", "map", "x", "y", "money", "party")


def _check_fresh(report: dict, label: str) -> None:
    """Checks a first save is a real, unlocked new game."""
    case.check(report["trainer"] not in ("", None),
               f"{label}: trainer name is empty: {report['trainer']!r}")
    case.check(report["seconds"] > 0,
               f"{label}: seconds is {report['seconds']}")
    case.check(report["badge_bits"] == 0,
               f"{label}: badge_bits is {report['badge_bits']:#x}")


def _go_downstairs(game: console.Console) -> None:
    """Walks from the bedroom to Mom downstairs, with shots."""
    game.shot("bedroom-start")
    if game.port.folder == "kohjoh":
        # Spawn is (6, 6) facing down (location_backup.c). The
        # stairs warp tile is (3, 4), stepped up into from (3, 5).
        # Tile path UP, LEFT*3, UP to the warp tile (grid.py on
        # matrix 72). Each leg is walked one count at a time with
        # a shot: the first press in a new direction only turns
        # the player, and shots settle the walk timing.
        # Route: north one tile, west three, north onto the warp
        # (grid.py path on matrix 72). Walked one count at a time
        # with shots, since a direction change costs a turn press.
        for step in range(2):
            play.walk(game, "UP*1")
            game.shot(f"bedroom-north-{step}")
        for step in range(4):
            play.walk(game, "LEFT*1")
            game.shot(f"bedroom-left-{step}")
        # Stairs warps fire on a horizontal step (the transition
        # in field_transition_tasks.c reads the facing direction),
        # so step west onto the tile from the east.
        play.walk(game, "RIGHT*1")
        game.shot("bedroom-east-0")
        play.walk(game, "RIGHT*1")
        game.shot("bedroom-east-1")
        play.walk(game, "UP*1")
        game.shot("bedroom-turn-up")
        play.walk(game, "UP*1")
        game.shot("bedroom-up-onto-row")
        for step in range(3):
            play.walk(game, "LEFT*1")
            game.shot(f"bedroom-stairs-west-{step}")
        game.shot("bedroom-stairs")
        game.run(120)
        # Downstairs (matrix 71): arrive by the stairs warp,
        # Mom at (6, 7) facing west. Step aside and face her.
        play.walk(game, "DOWN*3")
        game.shot("downstairs")
        play.walk(game, "RIGHT*3")
        game.shot("mom-approach")
    else:
        # Platinum still shows the TV message on entering the
        # bedroom, which locks movement; finish it first.
        play.finish_talking(game)
        # Spawn is (4, 6) facing up (location.c); the stairs warp
        # is (8, 4). Each leg gets a turn press plus its steps.
        play.walk(game, "DOWN*3")
        game.shot("bedroom-south")
        play.walk(game, "RIGHT*5")
        game.shot("bedroom-east")
        play.walk(game, "UP*5")
        game.shot("bedroom-stairs")
        game.run(120)
        game.shot("downstairs-arrive")


def _meet_mom(game: console.Console) -> None:
    """Triggers Mom's handout so the menu gains SAVE."""
    if game.port.folder == "kohjoh":
        # Walk south onto her tile row so the coord script opens
        # face to face, then advance her lines with A (B only
        # pages some of them).
        play.walk(game, "RIGHT*2 DOWN*1")
        game.shot("mom-beside")
        play.walk(game, "RIGHT*1")
        game.shot("mom-facing")
        play.talk(game)
    else:
        # Platinum's downstairs coord script calls out ("There
        # you are!"); let it finish before walking to her.
        play.finish_talking(game)
        game.shot("mom-called")
        # Mom stands at (7, 8) downstairs by the front door; step
        # south then east onto her row and talk. Her script asks
        # about the Journal and opens SAVE.
        play.walk(game, "DOWN*4")
        game.shot("mom-south")
        play.walk(game, "RIGHT*1")
        game.shot("mom-facing")
        play.talk(game)
    game.shot("mom-done")


def _make_first_save(run: case.Run) -> dict:
    """Plays a new game to its first save and returns the report."""
    game = run.game
    steps.new_game(run)
    _go_downstairs(game)
    _meet_mom(game)
    if game.port.folder == "sinjoh":
        # Platinum's save helper touches SAVE and answers the
        # prompts; a first save has no overwrite question.
        play.save(game)
        game.shot("saved-first")
    else:
        # Drive the save prompt by hand on HeartGold/SoulSilver:
        # the touch needs the menu cursor moved first, and the
        # first save answers one Yes box (touch_save_app.c).
        game.tap("X", 60)
        game.shot("menu-open")
        game.hold("DOWN", 20)
        game.hold("RIGHT", 20)
        game.run(60)
        game.shot("menu-cursor")
        game.touch(154, 92, 60)
        game.shot("save-prompt")
        game.run(400)
        game.shot("save-prompt-2")
        # YES box of the save prompt (yes_no_prompt.c hitboxes at
        # x=26, y=10 tiles, 6x4): centre (232, 96).
        game.touch(232, 96, 120)
        game.shot("save-confirm-1")
        game.until(lambda: game.save_path.exists()
                   and game.save_path.read_bytes() != b"\xff" * 524288,
                   "first save write", 3000, ["A"], 40)
        game.run(240)
        game.shot("saved-first")
    first = run.report()
    _check_fresh(first, "first save")
    return first


def _first_save(run: case.Run) -> None:
    """New game, first save, reload, save again: nothing changes."""
    game = run.game
    first = _make_first_save(run)
    game.reset()
    play.continue_game(game)
    game.shot("continued")
    play.finish_talking(game)
    play.save(game)
    game.shot("saved-second")
    second = run.report()
    _check_fresh(second, "second save")
    for field in _FIELDS:
        case.check(second[field] == first[field],
                   f"{field} changed across reload: "
                   f"{first[field]} -> {second[field]}")
    case.check(second["seconds"] >= first["seconds"],
               f"seconds went backwards: {first['seconds']} -> "
               f"{second['seconds']}")


def _choose_new_game(game: console.Console) -> None:
    """Picks NEW GAME on a menu that also offers Continue."""
    play.to_menu(game)
    game.shot("mainmenu")
    game.run(120)
    game.shot("mainmenu-settled")
    # Continue sits first; NEW GAME is one step down on both menus.
    game.tap("DOWN", 40)
    game.shot("mainmenu-newgame")
    game.tap("A", 120)
    game.run(200)
    # With a save on the card it warns that the new adventure
    # cannot be saved, offering "Begin adventure" first.
    game.shot("mainmenu-warning")
    game.tap("A", 120)


def _play_intro(game: console.Console) -> None:
    """Plays the professor intro to the bedroom (steps.new_game,
    minus its to_menu, which would press START on the menu)."""
    if game.port.folder == "kohjoh":
        game.until_screen("oakspeech", 600)
        game.run(120)
        game.touch(160, 190, 60)  # No info needed.
    start = game.frame
    while game.screen != "field":
        if game.frame - start > 25000:
            raise console.PlayError("the introduction never ended")
        if game.port.folder == "sinjoh" and "naming" not in game.screens:
            game.touch(160, 122, 10)
            if game.frame - start < 1700:
                game.tap("DOWN", 10)
                game.tap("DOWN", 10)
        game.tap("A", 30)
    game.run(200)
    game.shot("bedroom2")


def _try_save_over(game: console.Console) -> None:
    """Opens SAVE on the new game and answers its prompts."""
    if game.port.folder == "kohjoh":
        game.tap("X", 60)
        game.hold("DOWN", 20)
        game.hold("RIGHT", 20)
        game.run(60)
        game.touch(154, 92, 60)
    else:
        game.tap("X", 60)
        game.shot("save-over-menu")
        game.touch(275, 161, 60)
    game.run(600)
    game.shot("save-over-prompt")
    game.tap("A", 120)
    game.run(400)
    game.shot("save-over-after-yes")
    game.tap("A", 120)
    game.run(400)
    game.shot("save-over-done")


def _new_game_over_save(run: case.Run) -> None:
    """A new game must not touch the old save on the card.

    What should happen (source): choosing NEW GAME only re-inits
    the in-memory save (overlay_36.c NewGame_InitSaveData calls
    Save_InitDynamicRegion; it writes nothing). Saving then hits
    the guard in touch_save_app.c: Save_FileDoesNotBelongToPlayer
    (save.c: isNewGame && fileExists) prints the not-my-save
    message and fails without writing. Platinum has the same
    guard, SaveData_OverwriteCheck in savedata.c. The old file
    must survive byte for byte, and Continue must still load it.
    """
    game = run.game
    original = game.save_path.read_bytes()
    _choose_new_game(game)
    _play_intro(game)
    _go_downstairs(game)
    _meet_mom(game)
    case.check(game.save_path.read_bytes() == original,
               "playing a new game to Mom changed the old save file")
    game.shot("old-save-untouched")
    game.reset()
    play.continue_game(game)
    game.shot("continued-old")
    after = run.report()
    case.check(after["trainer"] == run.before["trainer"],
               f"old trainer {run.before['trainer']} is now "
               f"{after['trainer']}")
    case.check(after["party"] == run.before["party"],
               "old party changed after continuing it")
    # Now let the new game try to save over the old file.
    game.reset()
    _choose_new_game(game)
    _play_intro(game)
    _go_downstairs(game)
    _meet_mom(game)
    _try_save_over(game)
    case.check(game.save_path.read_bytes() == original,
               "the new game's save attempt overwrote the old file")
    game.reset()
    play.continue_game(game)
    game.shot("continued-old-again")
    after = run.report()
    case.check(after["trainer"] == run.before["trainer"],
               "old trainer gone after the save attempt")
    case.check(after["party"] == run.before["party"],
               "old party gone after the save attempt")


_FAST = "fast-text"
case.add("hg/new-game-over-save",
         case.Start("hg-master-2", edits=_FAST), _new_game_over_save)
case.add("ss/new-game-over-save",
         case.Start("ss-master-2", edits=_FAST), _new_game_over_save)
case.add("pt/new-game-over-save",
         case.Start("pt-lucky-6", edits=_FAST), _new_game_over_save)


_STARTERS = {"hg": {"Chikorita", "Cyndaquil", "Totodile"},
             "ss": {"Chikorita", "Cyndaquil", "Totodile"},
             "pt": {"Turtwig", "Chimchar", "Piplup"}}

# HeartGold/SoulSilver: the starter balls are the bg script at
# (8, 4) in Elm's lab (map 61, scr_seq_T20R0101_012); standing at
# (8, 5) facing up and pressing A runs ChooseStarter. No story
# variable gates it. Platinum: Route 201 map 344; walking north
# from (110, 860) crosses the VAR_FOLLOWER_RIVAL_STATE == 2 coord
# at (109, 857), which starts the rival following, and the
# ChooseStarterScene coord at (110, 857) then runs when the
# player next steps north in its range.
_HGSS_LAB = 61
_PT_ROUTE_201 = 344


def _place_next_to_starter(run: case.Run) -> None:
    """Moves the player in the first save beside the starter event.

    Only the player position (and fast text on Platinum) changes;
    the save is the port's own first save, made above.
    """
    game = run.game
    save = game.save_path
    if game.port.folder == "kohjoh":
        moved = save.with_suffix(".tmp")
        run.tools._run([run.tools._hgss_save, "location", "warp", save,
                        _HGSS_LAB, -1, "--x", 8, "--y", 5, "--direction", 0,
                        "--out", moved, "--force"])
        moved.replace(save)
    else:
        run.tools._run([run.tools._savetool, "prepare", save, save,
                        _FAST, "place", _PT_ROUTE_201, 110, 860, 0])


def _wait_free(game: console.Console) -> None:
    """Advances dialogue (and HGSS naming) until play stays free."""
    calm = 0
    for _ in range(400):
        game.settle()
        if game.screen == "naming":
            # HGSS nickname entry: OK confirms the empty name.
            game.touch(278, 98, 40)
            calm = 0
            continue
        if play.is_free(game):
            calm += 1
            if calm >= 8:
                return
            game.run(30)
        else:
            calm = 0
            game.tap("A", 20)
    game.shot("still-talking")
    raise console.PlayError("the starter scene never ended")


def _save_hgss(game: console.Console) -> None:
    """Saves on HGSS by menu buttons, as the first-save case does."""
    before = game.save_path.read_bytes()
    game.tap("X", 60)
    game.hold("DOWN", 20)
    game.hold("RIGHT", 20)
    game.run(60)
    game.touch(154, 92, 60)
    game.run(400)
    # YES box of the save prompt, as in _make_first_save.
    game.touch(232, 96, 120)
    game.until(lambda: game.save_path.read_bytes() != before,
               "starter save write", 3000, ["A"], 40)
    game.run(240)


def _choose_starter_hgss(game: console.Console) -> None:
    """Picks a starter from the balls in Elm's lab."""
    play.finish_talking(game)
    game.shot("at-balls")
    game.tap("A", 40)
    game.run(80)
    game.shot("starter-chooser")
    # Bottom-left ball; any starter proves the case.
    game.touch(80, 60, 80)
    game.shot("starter-picked")
    _wait_free(game)
    game.shot("starter-done")


def _walk_scene_north(game: console.Console, rounds: int = 600) -> None:
    """Holds north whenever free, advancing scene dialogue with A."""
    calm = 0
    for _ in range(rounds):
        if game.screen == "battle":
            return
        if play.is_free(game):
            calm += 1
            if calm > 3:
                game.hold("UP", 12)
            else:
                game.run(15)
        else:
            calm = 0
            game.tap("A", 15)


def _face_briefcase(game: console.Console) -> bool:
    """Talks to the briefcase until the starter choice opens."""
    routes = ("UP*1", "LEFT*1 UP*1", "LEFT*2 UP*1", "DOWN*1 LEFT*1 UP*1",
              "RIGHT*1 LEFT*2 UP*1", "DOWN*2 LEFT*2 UP*2")
    for route in routes:
        if game.screen != "field":
            return game.screen == "starter"
        play.walk(game, route)
        game.shot("briefcase-try")
        game.tap("A", 60)
        game.settle()
        if game.screen == "starter":
            return True
        if not play.is_free(game):
            # Talking to somebody else; let them finish and retry.
            play.finish_talking(game)
    return game.screen == "starter"


def _choose_starter_pt(game: console.Console) -> None:
    """Walks the Route 201 scene, picks a starter, fights the rival."""
    for _attempt in range(3):
        _walk_scene_north(game)
        game.shot("at-briefcase")
        if _face_briefcase(game):
            break
    else:
        game.shot("no-briefcase")
        raise console.PlayError("the briefcase never answered")
    game.shot("starter-chooser")
    for point in ((80, 60), (240, 60), (160, 60), (80, 140), (240, 140),
                  (160, 130)):
        game.touch(*point, 40)
        game.settle()
        if game.screen != "starter":
            break
    game.shot("starter-picked")
    for _ in range(300):
        if game.screen == "battle":
            break
        game.settle()
        if game.screen == "battle":
            break
        game.tap("A", 20)
    if game.screen != "battle":
        game.shot("no-rival-battle")
        raise console.PlayError("the rival battle never started")
    # The rival challenges right away; win or lose is fine. The
    # move names only need a first move with PP for battle.fight.
    party = [{"name": "Starter", "pp": [99, 99, 99, 99],
              "move_names": ["Tackle", "Growl", "", ""]}]
    battle.fight(game, party, {})
    game.until_screen("field", 3000, ["B"])
    # The scene warps the player home, where Mom talks about the
    # Running Shoes; A, not B, pages her lines.
    _wait_free(game)
    game.shot("starter-done")


def _check_starter(report: dict, label: str, port: str) -> None:
    """Checks a report holds exactly one healthy starter."""
    case.check(len(report["party"]) == 1,
               f"{label}: party holds {len(report['party'])} Pokemon")
    mon = report["party"][0]
    case.check(mon["name"] in _STARTERS[port],
               f"{label}: {mon['name']} is not a starter")
    case.check(mon["level"] >= 5,
               f"{label}: level {mon['level']} under 5")
    case.check(mon["legal"], f"{label}: starter is illegal")


def _starter(run: case.Run) -> None:
    """New game to the first Pokemon, save, reload, check party."""
    game = run.game
    first_save = _make_first_save(run)
    case.check(first_save["party"] == [],
               f"first save already holds {first_save['party']}")
    _place_next_to_starter(run)
    game.reset()
    play.continue_game(game)
    if game.port.folder == "kohjoh":
        _choose_starter_hgss(game)
        _save_hgss(game)
    else:
        _choose_starter_pt(game)
        play.save(game)
    game.shot("saved-starter")
    first = run.report()
    _check_starter(first, "first", run.game.port.name)
    game.reset()
    play.continue_game(game)
    game.shot("continued-starter")
    _wait_free(game)
    if game.port.folder == "kohjoh":
        _save_hgss(game)
    else:
        play.save(game)
    second = run.report()
    _check_starter(second, "second", run.game.port.name)
    case.check(second["party"] == first["party"],
               "starter changed across the reload")


for _port in ("hg", "ss", "pt"):
    case.add(f"{_port}/starter", None, _starter)


for _port in ("hg", "ss", "pt"):
    case.add(f"{_port}/first-save", None, _first_save)
