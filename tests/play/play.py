"""What a player does outside battle: continue, talk, walk, save."""

from __future__ import annotations

import console

_SAVE_BUTTON = {"kohjoh": (154, 92), "sinjoh": (275, 161)}


def to_menu(game: console.Console) -> None:
    """Skips the intro and title to the main menu."""
    game.until_screen("title", 2500, ["START"])
    for _ in range(6):
        # START also picks New Game, so never press it at an unseen menu.
        game.tap("START", 260)
        if "mainmenu" in game.screens:
            return  # Without a save it goes straight on to a new game.
    raise console.PlayError("the title screen would not give way")


def continue_game(game: console.Console) -> None:
    """Goes from power-on to standing in the field."""
    to_menu(game)
    # A picks Continue; B closes Platinum's journal, which A only pages.
    game.until_screen("field", 3000, ["A", "B", "B"])
    game.run(120)


def is_free(game: console.Console) -> bool:
    """Returns whether nobody is talking and the player can move."""
    if game.screen != "field":
        return False
    if game.port.folder == "kohjoh":
        # HeartGold dims its menu icons while a script runs.
        red, green, _ = game.picture().getpixel((35, 44))
        if 60 < red < 130 and green > 180:
            return False
    # A message box covers the foot of the top screen in white.
    screen = game.picture(top=True)
    foot = [screen.getpixel((x, y)) for x in range(60, 340, 5)
            for y in (194, 212, 230)]
    return sum(min(pixel) > 235 for pixel in foot) < len(foot) // 2


def finish_talking(game: console.Console, limit: int = 6000) -> None:
    """Presses B until the player has been free for a while."""
    start = game.frame
    calm = 0
    while calm < 5:
        if game.frame - start > limit:
            game.shot("still-talking")
            raise console.PlayError(f"still talking after {limit} pictures")
        if is_free(game):
            calm += 1
            game.run(20)
        else:
            calm = 0
            game.tap("B", 20)


def talk(game: console.Console) -> None:
    """Talks to whoever is in front, saying yes, until they are done."""
    game.tap("A", 40)
    if is_free(game):
        game.shot("nobody-there")
        raise console.PlayError("nobody answered")
    for _ in range(200):
        if is_free(game):
            break
        game.tap("A", 30)
    finish_talking(game)


def walk(game: console.Console, route: str) -> None:
    """Walks a route such as `UP*3 LEFT*1`, one tile per count."""
    for leg in route.split():
        key, count = leg.split("*")
        for _ in range(int(count)):
            game.hold(key, 9)
            game.run(9)


def save(game: console.Console) -> None:
    """Saves from the menu and waits for the file on the SD card.

    Raises:
        console.PlayError: If the save file never changed.
    """
    before = game.save_path.read_bytes() if game.save_path.exists() else b""
    if game.port.folder == "kohjoh":
        game.tap("X", 60)
    game.touch(*_SAVE_BUTTON[game.port.folder], 60)

    def written() -> bool:
        return (game.save_path.exists()
                and game.save_path.read_bytes() != before)

    game.until(written, "change to the save file", 2400, ["A"], 40)
    # The first change can be one block of several.
    game.run(240)
    for _ in range(8):
        game.tap("B", 20)


def find_battle(game: console.Console, limit: int = 8000) -> None:
    """Paces left and right in tall grass until something appears."""
    start = game.frame
    while game.screen != "battle":
        if game.frame - start > limit:
            game.shot("no-battle")
            raise console.PlayError(f"nothing wild in {limit} pictures")
        for key in ("LEFT", "RIGHT"):
            game.hold(key, 14)
            game.run(6)
        game.tap("B", 6)  # "Repel's effect wore off..."
