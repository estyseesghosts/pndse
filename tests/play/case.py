"""What a test case is, and how its starting save is made."""

from __future__ import annotations

from collections.abc import Callable, Sequence
import dataclasses
import json
from pathlib import Path
import subprocess
from typing import Any

import console
import saves


@dataclasses.dataclass(frozen=True)
class Start:
    """How to make a case's save from a real one.

    Attributes:
        save: A name from saves.toml.
        scene: A sav4hgss story scene to apply first, or an empty string.
        first: savetool edits to make before the scene. A scene refuses a
            bag holding an HM that its story has not handed out.
        flags: HeartGold event flags to set, by name.
        edits: savetool edits, as one string.
        place: Map, x, z and direction (0 up, 1 down, 2 left, 3 right).
        clear_flags: HeartGold event flags to clear, by name.
        johto: The Johto badges to hold, one bit each, or None to leave
            them. For SoulSilver, whose saves no scene accepts.
    """

    save: str
    scene: str = ""
    first: str = ""
    flags: tuple[str, ...] = ()
    edits: str = ""
    place: tuple[int, int, int, int] | None = None
    clear_flags: tuple[str, ...] = ()
    johto: int | None = None


class Tools:
    """The save tools, ready to run."""

    def __init__(self, savetool: Path, hgss_save: Path, registry: Path):
        self._savetool = savetool
        self._hgss_save = hgss_save
        self._registry = registry

    @staticmethod
    def _run(command: Sequence[object]) -> str:
        done = subprocess.run([str(part) for part in command],
                              capture_output=True, text=True, check=False)
        if done.returncode != 0:
            raise RuntimeError(
                f"{' '.join(str(part) for part in command)} failed:\n"
                f"{(done.stderr or done.stdout)[-1500:]}")
        return done.stdout

    def inspect(self, save: Path) -> dict[str, Any]:
        """Returns what a save holds."""
        return json.loads(self._run([self._savetool, "inspect", save]))

    def prepare(self, start: Start, source: Path, out: Path) -> None:
        """Writes the save a case starts from.

        A legal party is guaranteed: savetool refuses to write another.
        """
        out.write_bytes(saves.read_raw(source))
        platinum = self.inspect(out)["game"] == "Pt"
        if start.first:
            self._run([self._savetool, "prepare", out, out,
                       *start.first.split()])
        if start.scene:
            self._hgss(["story", "scene", "apply", start.scene, out], out,
                       "scenes")
        if start.johto is not None:
            self._hgss(["trainer", "badges", "set", out, "--johto",
                        start.johto], out)
        for flag in start.flags:
            self._hgss(["flag", "set", out, flag, "true"], out, "symbols")
        for flag in start.clear_flags:
            self._hgss(["flag", "set", out, flag, "false"], out, "symbols")
        edits = start.edits.split()
        if platinum and start.place:
            edits += ["place", *map(str, start.place)]
        self._run([self._savetool, "prepare", out, out, *edits])
        if start.place and not platinum:
            where, x, z, direction = start.place
            self._hgss(["location", "warp", out, where, -1, "--x", x, "--y",
                        z, "--direction", direction], out)

    def _hgss(self, command: list[object], out: Path,
              registry: str = "") -> None:
        extra: list[object] = []
        if registry:
            extra = [f"--{registry}",
                     self._registry / f"hgss-us.{registry}.json"]
        made = out.with_suffix(".tmp")
        self._run([self._hgss_save, *command, "--out", made, "--force",
                   *extra])
        made.replace(out)


@dataclasses.dataclass
class Run:
    """What a case's function gets.

    Attributes:
        game: The console, switched on.
        before: The report on the starting save; empty for a new card.
        source: The file the starting save came from, if any.
    """

    game: console.Console
    before: dict[str, Any]
    tools: Tools

    def report(self) -> dict[str, Any]:
        """Returns what the save on the console's card holds now."""
        return self.tools.inspect(self.game.save_path)


@dataclasses.dataclass(frozen=True)
class Case:
    """One test.

    Attributes:
        name: `port/what`, unique.
        start: Where it starts, or None for a card with no save.
        play: Plays it, and raises PlayError when something is wrong.
        damage: Changes the bytes put on the card, for import tests.
        verbatim: Put the source file on the card byte for byte,
            instead of its unpacked raw 512 KiB. The `before` report
            still comes from the unpacked raw copy.
    """

    name: str
    start: Start | None
    play: Callable[[Run], None]
    damage: Callable[[bytes], bytes] | None = None
    verbatim: bool = False

    @property
    def port(self) -> str:
        """The port the case runs on."""
        return self.name.split("/")[0]


CASES: dict[str, Case] = {}


def add(name: str, start: Start | None, play: Callable[[Run], None],
        damage: Callable[[bytes], bytes] | None = None,
        verbatim: bool = False) -> None:
    """Registers a case.

    Raises:
        ValueError: If the name is taken.
    """
    if name in CASES:
        raise ValueError(f"two cases are called {name}")
    CASES[name] = Case(name, start, play, damage, verbatim)


def check(ok: bool, message: str) -> None:
    """Fails the case with `message` unless `ok`."""
    if not ok:
        raise console.PlayError(message)
