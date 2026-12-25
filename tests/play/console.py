"""A console with one game in it, driven the way a player would.

Everything waits on what the game reports (its `[screen]` log lines, or its
save file changing) instead of on fixed frame numbers, so a case keeps
working when a build gets faster or slower.
"""

from __future__ import annotations

from collections.abc import Callable, Iterable
import dataclasses
import io
import json
from pathlib import Path
import re
import shutil

from PIL import Image

import lotus

# The guest writes its log out every half second: 30 pictures.
_LOG_LAG = 40
_LONGEST_RUN = 60
# Ten minutes of play. Nothing here needs it, so whatever does is stuck.
_BUDGET = 36000
# 2026-06-15 12:00 UTC: a Monday at noon, so shops and gyms are open.
_POWER_ON = 1781524800
_SCREEN = re.compile(r"\[screen\] (\S+) \(")
_TROUBLE = re.compile(
    r"\[fatal\]|assert|FAILED|import failed|cannot open|lines dropped",
    re.IGNORECASE)


class PlayError(AssertionError):
    """The game did not do what the case expected."""


class CrashError(PlayError):
    """The game stopped, or reported something fatal."""


@dataclasses.dataclass(frozen=True)
class Port:
    """What one game needs on the SD card.

    Attributes:
        name: Short name used in case IDs and the settings file.
        folder: The port's folder under `sdmc:/3ds`.
        edition: Base name of the pack, save and log files.
        artifact: The .3dsx to run.
        pack: The game data pack.
        manifest: The pack's manifest.
    """

    name: str
    folder: str
    edition: str
    artifact: Path
    pack: Path
    manifest: Path


class Console:
    """One powered-on console.

    Attributes:
        frame: Pictures shown since power-on.
        port: The game that is running.
    """

    def __init__(self, port: Port, lotus_home: Path, work: Path,
                 save: Path | None, renderer: str = "vulkan"):
        """Stages the SD card and switches the console on.

        Args:
            port: The game to run.
            lotus_home: A Lotus release folder.
            work: An empty folder for this run's card and pictures.
            save: The save to put on the card, or None for a new card.
            renderer: `vulkan`, or `software` for exact pictures.
        """
        self.port = port
        self.frame = 0
        self._work = work
        self._shots = 0
        self._log_text = ""
        software = renderer == "software"
        sessions = work / "sessions"
        sessions.mkdir(parents=True)
        config = work / "host.json"
        config.write_text(json.dumps({
            "worker": str(lotus_home / "runtimes/citnlo/ctr-worker"),
            "storage_root": str(sessions),
            "assets": {"game": str(port.artifact)},
            "allow_control": True,
            "prefer_vulkan": not software,
            "profile": {
                "graphics_api": 0 if software else 2,
                # As fast as the host goes, and the same every time: the
                # clock starts at _POWER_ON whatever the time is here.
                "frame_limit": 0.0,
                "init_clock": 1,
                "init_time": _POWER_ON,
                "deterministic_async_operations": True,
            },
        }), encoding="utf-8")
        self._lotus = lotus.Lotus(lotus_home / "bin/lotus-mcp", config)
        try:
            self._session = self._lotus.call(
                "lotus_create_session", asset="game")["session"]
            self._card = (sessions / "scratch" / self._session / "sdmc/3ds" /
                          port.folder)
            self._stage(save)
            self._lotus.call("lotus_control", session=self._session,
                             operation="reset")
        except BaseException:
            self._lotus.close()
            raise

    def __enter__(self) -> Console:
        return self

    def __exit__(self, *unused_error: object) -> None:
        self._lotus.close()

    def _stage(self, save: Path | None) -> None:
        for folder in ("data", "saves", "logs"):
            (self._card / folder).mkdir(parents=True, exist_ok=True)
        data = self._card / "data"
        shutil.copyfile(self.port.pack, data / f"{self.port.edition}.pak")
        shutil.copyfile(self.port.manifest,
                        data / f"{self.port.edition}.manifest.json")
        if save is not None:
            shutil.copyfile(save, self.save_path)

    @property
    def save_path(self) -> Path:
        """The save file on the console's SD card."""
        return self._card / "saves" / f"{self.port.edition}.sav"

    @property
    def log(self) -> str:
        """The guest's log so far. It trails the game by half a second."""
        return self._log_text

    @property
    def screens(self) -> list[str]:
        """Every screen the game has entered, oldest first."""
        return _SCREEN.findall(self._log_text)

    @property
    def screen(self) -> str:
        """The screen the game last entered, or an empty string."""
        return self.screens[-1] if self.screens else ""

    def reset(self) -> None:
        """Switches the console off and on again with the same SD card."""
        self._lotus.call("lotus_control", session=self._session,
                         operation="reset")
        self.frame = 0
        (self._card / "logs" / f"{self.port.edition}.log").unlink(
            missing_ok=True)
        self._log_text = ""

    def run(self, frames: int) -> None:
        """Lets time pass.

        Raises:
            CrashError: If the game died or logged a fatal line.
            PlayError: If the case has used up its pictures.
        """
        target = self.frame + frames
        if target > _BUDGET:
            raise PlayError(f"still going after {_BUDGET} pictures; screens: "
                            f"{' > '.join(self.screens[-6:])}")
        while self.frame < target:
            step = min(_LONGEST_RUN, target - self.frame)
            try:
                status = self._lotus.call(
                    "lotus_run_until", session=self._session, frames=step)
            except lotus.LotusError as error:
                done = error.detail.get("frames", 0)
                if (error.detail.get("last_error") != "host_deadline"
                        or done <= self.frame):
                    raise CrashError(f"emulation stopped: {error}") from error
                self.frame = done
                continue
            if status.get("last_error"):
                raise CrashError(f"the game stopped: {status['last_error']}")
            self.frame = status["frames"]
        self._check_log()

    def _check_log(self) -> None:
        logs = self._card / "logs"
        path = logs / f"{self.port.edition}.log"
        if path.is_file():
            self._log_text = path.read_text(encoding="utf-8", errors="replace")
        if (logs / "crash.txt").is_file():
            crash = (logs / "crash.txt").read_text(errors="replace")
            raise CrashError(f"crash.txt was written:\n{crash[:2000]}")
        trouble = _TROUBLE.search(self._log_text)
        if trouble:
            start = self._log_text.rfind("\n", 0, trouble.start()) + 1
            line = self._log_text[start:].split("\n", 1)[0]
            raise CrashError(f"the log says: {line.strip()}")

    def _input(self, buttons: int, point: tuple[int, int] | None) -> None:
        x, y = point or (0, 0)
        self._lotus.call(
            "lotus_input", session=self._session, owner="live",
            buttons=buttons, x=x, y=y, touch=point is not None)

    def hold(self, keys: str, frames: int) -> None:
        """Holds keys such as `UP` or `DOWN+B`, then lets go."""
        mask = 0
        for key in keys.split("+"):
            mask |= lotus.BUTTONS[key]
        self._input(mask, None)
        self.run(frames)
        self._input(0, None)

    def tap(self, keys: str, wait: int = 20) -> None:
        """Presses keys once and lets `wait` pictures pass."""
        self.hold(keys, 5)
        self.run(wait)

    def touch(self, x: int, y: int, wait: int = 20) -> None:
        """Taps the bottom screen, in 320x240 3DS coordinates."""
        self._input(0, (x, y))
        self.run(6)
        self._input(0, None)
        self.run(wait)

    def until(self, done: Callable[[], bool], what: str, limit: int,
              press: Iterable[str] = (), every: int = 20) -> None:
        """Waits for something, pressing keys in turn meanwhile.

        Args:
            done: Returns whether it has happened.
            what: What is awaited, for the failure message.
            limit: Pictures to allow before giving up.
            press: Keys to press in turn while waiting; may be empty.
            every: Pictures between presses.

        Raises:
            PlayError: If `limit` pictures passed first.
        """
        start = self.frame
        keys = tuple(press)
        turn = 0
        while not done():
            if self.frame - start > limit:
                self.shot("stuck")
                raise PlayError(
                    f"no {what} within {limit} pictures; screens so far: "
                    f"{' > '.join(self.screens[-8:])}")
            if keys:
                self.tap(keys[turn % len(keys)], every)
                turn += 1
            else:
                self.run(every)

    def until_screen(self, name: str, limit: int = 1200,
                     press: Iterable[str] = ()) -> None:
        """Waits until the game's current screen is `name`."""
        self.until(lambda: self.screen == name, f"{name} screen", limit, press)

    def settle(self) -> None:
        """Lets the log catch up with the game."""
        self.run(_LOG_LAG)

    def picture(self, top: bool = False) -> Image.Image:
        """Returns the 320x240 bottom screen, or the 400x240 top one."""
        screens = self._lotus.pictures(self._session)
        return Image.open(io.BytesIO(screens[0 if top else 1])).convert("RGB")

    def shot(self, name: str) -> tuple[Path, Path]:
        """Saves both screens and returns the top and bottom files."""
        self._shots += 1
        stem = f"{self._shots:02}-{name}"
        paths = (self._work / f"{stem}-top.png",
                 self._work / f"{stem}-bottom.png")
        pictures = self._lotus.pictures(self._session)
        for path, picture in zip(paths, pictures):
            path.write_bytes(picture)
        return paths
