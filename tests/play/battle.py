"""Fights a battle by reading the bottom screen and touching it.

B is safe everywhere: it advances text, declines a switch, and does nothing
at the FIGHT menu. So a battle is B until a menu shows, then one choice.
"""

from __future__ import annotations

from collections.abc import Mapping, Sequence
import dataclasses
import enum
from typing import Any

from PIL import Image

import console

_FIGHT = (160, 100)
_RUN = (160, 225)
_BAG = (50, 215)
_SHIFT = (160, 90)
_BACK = (300, 220)
_YES = (160, 80)
_NO = (160, 174)
_HEAL_POCKET = (80, 60)
_FULL_RESTORE = (240, 40)
_USE = (160, 220)
_MOVES = ((80, 60), (240, 60), (80, 145), (240, 145))
_SLOTS = ((78, 32), (235, 38), (78, 90), (235, 98), (78, 150), (235, 158))
# Some prompts only end on yes, such as "stop learning this move?".
_PATIENCE = 45


class Menu(enum.Enum):
    """What the bottom screen offers during a battle."""

    NONE = enum.auto()
    ACTION = enum.auto()
    MOVES = enum.auto()
    PARTY = enum.auto()
    MUST_SWITCH = enum.auto()
    MEMBER = enum.auto()
    YES_NO = enum.auto()
    BAG = enum.auto()
    BAG_ITEMS = enum.auto()
    ITEM = enum.auto()
    TARGET = enum.auto()


def _near(pixel: tuple[int, ...], wanted: tuple[int, ...]) -> bool:
    return all(abs(a - b) <= 24 for a, b in zip(pixel, wanted))


def _grey(pixel: tuple[int, ...]) -> bool:
    return max(pixel) - min(pixel) <= 20 and 50 <= pixel[0] <= 190


def _message_ink(screen: Image.Image, x0: int, x1: int) -> int:
    """Counts dark text pixels in the party message strip."""
    count = 0
    for y in range(212, 229):
        for x in range(x0, x1):
            red, green, blue = screen.getpixel((x, y))
            if red < 120 and green < 120 and blue < 130:
                count += 1
    return count


def _low_hp(game: console.Console) -> bool:
    """Returns whether the active Pokemon is below half HP.

    The player's HP bar on the top screen runs from x 290 to 349
    (60 pixels) on row 150, green above half, yellow at half or
    below, red near the end. Empty pixels are black, as is the
    row's border, so only the middle row counts.
    """
    def filled_px() -> int:
        screen = game.picture(top=True)
        filled = 0
        for x in range(290, 350):
            red, green, blue = screen.getpixel((x, 150))
            if (red < 120 and green > 140 and blue < 120
                    or red > 180 and green > 120 and blue < 80
                    or red > 150 and green < 100 and blue < 100):
                filled += 1
        return filled

    if filled_px() >= 30:
        return False
    # A bar still filling or draining when the menu opens may read
    # low for a pictures' span, so count again once it has settled.
    game.run(45)
    return filled_px() < 30


def menu(game: console.Console) -> Menu:
    """Returns the battle menu now on the bottom screen."""
    screen = game.picture()
    button_blue = (25, 107, 181)
    # The bag shares the party screen's blue buttons, so read it first.
    # Its pockets are orange, its items green, and an item's detail
    # screen has a green USE button beside the blue back button.
    if _near(screen.getpixel((80, 40)), (206, 132, 0)):
        return Menu.BAG
    if _near(screen.getpixel((20, 228)), (90, 173, 41)):
        return Menu.ITEM
    if _near(screen.getpixel((80, 40)), (90, 173, 41)):
        return Menu.BAG_ITEMS
    if (_near(screen.getpixel((50, 215)), (41, 148, 206))
            and _near(screen.getpixel((270, 215)), (41, 148, 206))):
        return Menu.MOVES
    if _near(screen.getpixel((160, 75)), (239, 58, 58)):
        red, _, blue = screen.getpixel((50, 215))
        orange = red > 150 and blue < 80
        return Menu.ACTION if orange else Menu.YES_NO
    if _near(screen.getpixel((300, 228)), button_blue):
        if _near(screen.getpixel((20, 228)), button_blue):
            return Menu.MEMBER
        # Choosing an item's target looks like switching, but its
        # message ("Use on which Pokemon?") has ink far to the right
        # where "Choose a Pokemon." has none.
        if _message_ink(screen, 90, 160) > 170:
            return Menu.TARGET
        return Menu.PARTY
    # With somebody fainted there is no going back, and the button is grey:
    # dark in Platinum, light in HeartGold.
    if (_grey(screen.getpixel((285, 212)))
            and _grey(screen.getpixel((300, 228)))
            and _near(screen.getpixel((20, 228)), (255, 255, 255))
            and _near(screen.getpixel((200, 228)), (255, 255, 255))):
        return Menu.MUST_SWITCH
    return Menu.NONE


@dataclasses.dataclass
class Team:
    """The party as the battle sees it, active member first.

    Attributes:
        members: Party members from a save report.
        plan: Move names to prefer, best first, by species name.
        turns: Moves chosen so far.
        faints: Members sent in after another fainted.
        declined: Whether the last thing answered was a no.
        heals: Full Restores used on the active member.
    """

    members: list[dict[str, Any]]
    plan: Mapping[str, Sequence[str]]
    turns: int = 0
    faints: int = 0
    declined: bool = False
    heals: int = 0

    def pick_move(self) -> int:
        """Returns the slot of the best move with PP left, and spends one."""
        active = self.members[0]
        names = active["move_names"]
        wanted = [names.index(name)
                  for name in self.plan.get(active["name"], ())
                  if name in names]
        for slot in (*wanted, 0, 1, 2, 3):
            if active["pp"][slot] > 0:
                active["pp"][slot] -= 1
                return slot
        return 0  # The game uses Struggle by itself.


def _can_fight(screen: Image.Image, slot: int) -> bool:
    """Returns whether a party slot is filled and not the orange of a faint."""
    x, y = _SLOTS[slot]
    pixels = [screen.getpixel((x + dx, y + dy))
              for dx in range(-60, 61, 6) for dy in range(-16, 17, 4)]
    fainted = sum(r > 150 and r > b + 80 and g < r - 60
                  for r, g, b in pixels)
    empty = sum(max(p) - min(p) < 14 and 150 < p[0] < 200 for p in pixels)
    return fainted < len(pixels) // 4 and empty < len(pixels) // 2


def _send_next(game: console.Console, team: Team) -> None:
    """Sends in the first member who can fight."""
    team.faints += 1
    screen = game.picture()
    for slot in range(1, len(team.members)):
        if team.members[slot]["egg"] or not _can_fight(screen, slot):
            continue
        game.touch(*_SLOTS[slot], 60)
        game.touch(*_SHIFT, 60)
        team.members[0], team.members[slot] = (
            team.members[slot], team.members[0])
        return
    game.shot("nobody-left")
    raise console.PlayError("nobody left to send in, but the battle goes on")


def wait_menu(game: console.Console, limit: int = 6000) -> Menu:
    """Presses B until a menu shows or the battle ends.

    Returns:
        The menu, or Menu.NONE when the battle is over.
    """
    start = game.frame
    presses = 0
    while game.screen == "battle":
        found = menu(game)
        if found is not Menu.NONE:
            return found
        if game.frame - start > limit:
            game.shot("stuck")
            raise console.PlayError(f"no battle menu in {limit} pictures")
        presses += 1
        game.tap("A" if presses % _PATIENCE == 0 else "B", 20)
    return Menu.NONE


def _touch_until(game: console.Console, point: tuple[int, int],
                 wanted: Menu) -> None:
    """Polls for the wanted menu, touching again while it slides in."""
    start = game.frame
    while menu(game) is not wanted:
        if game.frame - start > 3000:
            game.shot("heal-stuck")
            raise console.PlayError(f"no {wanted.name} while healing")
        game.touch(*point, 10)
        game.run(10)


def _heal_active(game: console.Console, team: Team) -> None:
    """Uses one Full Restore on the active member from the bag."""
    _touch_until(game, _BAG, Menu.BAG)
    _touch_until(game, _HEAL_POCKET, Menu.BAG_ITEMS)
    _touch_until(game, _FULL_RESTORE, Menu.ITEM)
    _touch_until(game, _USE, Menu.TARGET)
    game.touch(*_SLOTS[0], 10)
    start = game.frame
    while menu(game) is Menu.TARGET:
        if game.frame - start > 3000:
            game.shot("heal-stuck")
            raise console.PlayError("the Full Restore would not take")
        game.touch(*_SLOTS[0], 10)
        game.run(10)
    team.heals += 1


def fight(game: console.Console, party: Sequence[Mapping[str, Any]],
          plan: Mapping[str, Sequence[str]] | None = None,
          max_turns: int = 120, heal: bool = False) -> Team:
    """Fights until the battle ends, won or lost.

    Args:
        game: A console whose current screen is `battle`.
        party: The party from a save report.
        plan: Move names to prefer, best first, by species name.
        max_turns: Turns to allow.
        heal: Use a Full Restore instead of fighting when the active
            Pokemon is well below half its HP.

    Returns:
        The team as it ended up.
    """
    team = Team([{**member, "pp": list(member["pp"])} for member in party],
                plan or {})
    while (found := wait_menu(game)) is not Menu.NONE:
        if found is Menu.YES_NO:
            # Switch? No. Forget a move for this one? No. Then give up on
            # learning it? That one is a yes.
            game.touch(*(_YES if team.declined else _NO), 60)
            team.declined = not team.declined
            continue
        team.declined = False
        if found is Menu.ACTION and heal and _low_hp(game):
            _heal_active(game, team)
        elif found is Menu.ACTION:
            game.touch(*_FIGHT, 30)
        elif found is Menu.MOVES:
            if team.turns >= max_turns:
                game.shot("too-long")
                raise console.PlayError(f"not over after {max_turns} turns")
            game.touch(*_MOVES[team.pick_move()], 40)
            team.turns += 1
        elif found is Menu.MUST_SWITCH:
            _send_next(game, team)
        else:
            game.touch(*_BACK, 60)
    return team


def run_away(game: console.Console, tries: int = 12) -> None:
    """Runs from a wild battle, trying again when the foe is faster."""
    for _ in range(tries):
        if wait_menu(game) is Menu.NONE:
            return
        game.touch(*_RUN, 60)
    if wait_menu(game) is not Menu.NONE:
        raise console.PlayError(f"could not run away in {tries} tries")


def throw_ball(game: console.Console) -> None:
    """Throws the first ball in the bag. The FIGHT menu must be up."""
    game.touch(*_BAG, 90)
    game.touch(240, 60, 60)
    game.touch(80, 40, 60)
    game.touch(160, 220, 60)


def catch(game: console.Console, balls: int = 15) -> int:
    """Throws balls until the wild Pokemon is caught.

    Returns:
        How many balls it took.
    """
    for thrown in range(balls + 1):
        found = wait_menu(game)
        if found is Menu.YES_NO:
            game.touch(*_NO, 60)  # No nickname.
            found = wait_menu(game)
        if found is Menu.NONE:
            return thrown
        throw_ball(game)
    raise console.PlayError(f"not caught with {balls} balls")
