#!/usr/bin/env python3
"""Plays both ports from real saves and checks what the saves say after.

    python3 run.py                 every case
    python3 run.py hg/gym-* pt/*   only these
    python3 run.py --list          their names

Reads local.toml beside this file; copy local.example.toml to start one.
Exits 1 if a case failed, and says which were skipped for want of a save.
"""

from __future__ import annotations

import argparse
from concurrent import futures
import dataclasses
import fnmatch
import json
from pathlib import Path
import shutil
import sys
import time
import tomllib
import traceback
from typing import Any

import case
import cases_files  # pylint: disable=unused-import
import cases_heartgold  # pylint: disable=unused-import
import cases_newgame  # pylint: disable=unused-import
import cases_platinum  # pylint: disable=unused-import
import cases_soulsilver  # pylint: disable=unused-import
import console
import lotus
import saves

_HERE = Path(__file__).resolve().parent


@dataclasses.dataclass(frozen=True)
class Result:
    """How one case went.

    Attributes:
        name: The case.
        state: `pass`, `fail` or `skip`.
        seconds: Real time taken.
        why: What went wrong, or an empty string.
    """

    name: str
    state: str
    seconds: float
    why: str = ""


@dataclasses.dataclass(frozen=True)
class Setup:
    """Everything the local settings name."""

    lotus_home: Path
    ports: dict[str, console.Port]
    tools: case.Tools
    sources: dict[str, Path]
    out: Path
    renderer: str


def _path(value: str) -> Path:
    return Path(value).expanduser()


def _load(settings: Path, out: Path, renderer: str) -> Setup:
    local = tomllib.loads(settings.read_text(encoding="utf-8"))
    ports = {
        name: console.Port(
            name, port["folder"], port["edition"], _path(port["artifact"]),
            _path(port["pack"]), _path(port["manifest"]))
        for name, port in local["ports"].items()}
    catalog = tomllib.loads((_HERE / "saves.toml").read_text("utf-8"))
    found = saves.find(map(_path, local["saves"]),
                       {entry["sha256"] for entry in catalog.values()})
    return Setup(
        _path(local["lotus"]), ports,
        case.Tools(_path(local["savetool"]), _path(local["hgss_save"]),
                   _path(local["hgss_registry"])),
        {name: found[entry["sha256"]] for name, entry in catalog.items()
         if entry["sha256"] in found},
        out, renderer)


def _play(setup: Setup, test: case.Case) -> Result:
    began = time.monotonic()
    work = setup.out / test.name.replace("/", "-")
    work.mkdir(parents=True)

    def result(state: str, why: str = "") -> Result:
        return Result(test.name, state, time.monotonic() - began, why)

    if test.port not in setup.ports:
        return result("skip", f"no [ports.{test.port}] in the settings")
    before: dict[str, Any] = {}
    save = None
    if test.start:
        source = setup.sources.get(test.start.save)
        if source is None:
            return result("skip", f"no file holds {test.start.save}")
        save = work / "start.sav"
        try:
            setup.tools.prepare(test.start, source, save)
            before = setup.tools.inspect(save)
        except (RuntimeError, saves.SaveError) as error:
            return result("fail", f"preparing the save: {error}")
        if test.verbatim:
            # The game must see the emulator file as it is; `before`
            # still describes the save unpacked from it, not the
            # copy prepare rewrote from it.
            raw = work / "raw.sav"
            raw.write_bytes(saves.read_raw(source))
            before = setup.tools.inspect(raw)
            shutil.copyfile(source, save)
        if test.damage:
            save.write_bytes(test.damage(save.read_bytes()))
    try:
        with console.Console(setup.ports[test.port], setup.lotus_home, work,
                             save, setup.renderer) as game:
            try:
                test.play(case.Run(game, before, setup.tools))
                return result("pass")
            except (console.PlayError, RuntimeError) as error:
                return result("fail", str(error))
            except Exception:  # pylint: disable=broad-exception-caught
                # A mistake in one case must not cost the others.
                return result("fail", traceback.format_exc())
            finally:
                (work / "log.txt").write_text(game.log, encoding="utf-8")
                if game.save_path.exists():
                    shutil.copyfile(game.save_path, work / "end.sav")
                try:
                    game.shot("end")
                except lotus.LotusError:
                    pass  # A stopped emulator has no last picture.
    except lotus.LotusError as error:
        return result("fail", f"Lotus: {error}")
    finally:
        # The card holds a copy of the game's data; everything else is small.
        shutil.rmtree(work / "sessions", ignore_errors=True)


def main() -> int:
    """Runs the chosen cases and returns the exit code."""
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("cases", nargs="*", default=["*"],
                        help="names, with * for any text")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--settings", type=Path,
                        default=_HERE / "local.toml")
    parser.add_argument("--out", type=Path, required=False,
                        help="results folder (default: out in the settings)")
    parser.add_argument("--renderer", choices=("vulkan", "software"),
                        default="vulkan")
    arguments = parser.parse_args()
    chosen = [test for name, test in case.CASES.items()
              if any(fnmatch.fnmatch(name, want) for want in arguments.cases)]
    if arguments.list:
        print("\n".join(test.name for test in chosen))
        return 0
    if not chosen:
        parser.error("no case has that name; try --list")
    out = arguments.out or _path(tomllib.loads(
        arguments.settings.read_text(encoding="utf-8"))["out"])
    # Lotus runs in a folder of its own, so a relative path would be lost.
    out = out.resolve() / time.strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True)
    setup = _load(arguments.settings, out, arguments.renderer)
    results = []
    with futures.ThreadPoolExecutor(arguments.jobs) as pool:
        for done in futures.as_completed(
                pool.submit(_play, setup, test) for test in chosen):
            outcome = done.result()
            results.append(outcome)
            print(f"{outcome.state:4} {outcome.name:24} "
                  f"{outcome.seconds:5.1f} s  {outcome.why}", flush=True)
    results.sort(key=lambda outcome: outcome.name)
    (out / "results.json").write_text(json.dumps(
        [dataclasses.asdict(outcome) for outcome in results], indent=1),
        encoding="utf-8")
    count = {state: sum(outcome.state == state for outcome in results)
             for state in ("pass", "fail", "skip")}
    print(f"{count['pass']} passed, {count['fail']} failed, "
          f"{count['skip']} skipped. Pictures and saves: {out}")
    return 1 if count["fail"] else 0


if __name__ == "__main__":
    sys.exit(main())
