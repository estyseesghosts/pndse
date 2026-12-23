"""Loads and validates xtask.toml."""

from __future__ import annotations

from collections.abc import Mapping
import dataclasses
import pathlib
import tomllib
from typing import Any

FILE_NAME = "xtask.toml"

CHECK_NAMES = ("line-limit", "fmt", "unbraced", "own-header", "headers",
               "guards", "forbidden", "engine-pin")
BASELINE_CHECKS = ("fmt", "unbraced", "own-header")


class ConfigError(Exception):
    """The configuration or the command line cannot be acted on."""


@dataclasses.dataclass(frozen=True)
class Forbidden:
    """A pattern that must not appear in files whose path matches."""

    path: str
    pattern: str
    reason: str


@dataclasses.dataclass(frozen=True)
class Command:
    """A configured test suite or build."""

    command: tuple[str, ...]
    requires: tuple[str, ...] = ()


@dataclasses.dataclass(frozen=True)
class Config:
    """The contents of xtask.toml, with defaults filled in."""

    source_dirs: tuple[str, ...]
    exclude: tuple[str, ...]
    include_dirs: tuple[str, ...]
    line_limit: int
    checks: tuple[str, ...]
    check_exclude: Mapping[str, tuple[str, ...]]
    line_limit_exceptions: Mapping[str, int]
    baseline: Mapping[str, Mapping[str, int]]
    forbidden: tuple[Forbidden, ...]
    stub_include_dirs: tuple[str, ...]
    header_skip: Mapping[str, str]
    tests: Mapping[str, Command]
    build: Command


def _strings(value: Any, key: str) -> tuple[str, ...]:
    if not isinstance(value, list) or not all(
            isinstance(item, str) for item in value):
        raise ConfigError(f"{key} must be a list of strings")
    return tuple(value)


def _table(value: Any, key: str) -> dict[str, Any]:
    if not isinstance(value, dict):
        raise ConfigError(f"{key} must be a table")
    return value


def _counts(value: Any, key: str) -> dict[str, int]:
    table = _table(value, key)
    for path, count in table.items():
        if type(count) is not int or count <= 0:  # pylint: disable=unidiomatic-typecheck
            raise ConfigError(f"{key}.{path!r} must be a positive integer")
    return table


def _known(table: Mapping[str, Any], allowed: tuple[str, ...],
           key: str) -> None:
    unknown = sorted(set(table) - set(allowed))
    if unknown:
        raise ConfigError(f"unknown keys in {key}: {', '.join(unknown)}")


def _command(value: Any, key: str) -> Command:
    table = _table(value, key)
    _known(table, ("command", "requires"), key)
    return Command(
        _strings(table.get("command", []), f"{key}.command"),
        _strings(table.get("requires", []), f"{key}.requires"))


def _forbidden(value: Any) -> tuple[Forbidden, ...]:
    if not isinstance(value, list):
        raise ConfigError("forbidden must be an array of tables")
    rules = []
    for entry in value:
        table = _table(entry, "forbidden")
        keys = ("path", "pattern", "reason")
        _known(table, keys, "forbidden")
        if not all(isinstance(table.get(k), str) for k in keys):
            raise ConfigError("each forbidden rule needs path, pattern, reason")
        rules.append(Forbidden(*(table[k] for k in keys)))
    return tuple(rules)


def parse(data: Mapping[str, Any]) -> Config:
    """Returns the validated configuration.

    Raises:
        ConfigError: A key is unknown or has the wrong shape.
    """
    _known(data, ("source_dirs", "exclude", "include_dirs", "line_limit",
                  "checks", "check_exclude", "line_limit_exceptions",
                  "baseline", "forbidden", "headers", "tests", "build"),
           FILE_NAME)
    checks = _strings(data.get("checks", list(CHECK_NAMES)), "checks")
    _known(dict.fromkeys(checks), CHECK_NAMES, "checks")
    check_exclude = _table(data.get("check_exclude", {}), "check_exclude")
    _known(check_exclude, CHECK_NAMES, "check_exclude")
    baseline = _table(data.get("baseline", {}), "baseline")
    _known(baseline, BASELINE_CHECKS, "baseline")
    headers = _table(data.get("headers", {}), "headers")
    _known(headers, ("stub_include_dirs", "skip"), "headers")
    tests = _table(data.get("tests", {}), "tests")
    line_limit = data.get("line_limit", 1500)
    if type(line_limit) is not int or line_limit <= 0:  # pylint: disable=unidiomatic-typecheck
        raise ConfigError("line_limit must be a positive integer")
    return Config(
        source_dirs=_strings(data.get("source_dirs", []), "source_dirs"),
        exclude=_strings(data.get("exclude", []), "exclude"),
        include_dirs=_strings(data.get("include_dirs", []), "include_dirs"),
        line_limit=line_limit,
        checks=checks,
        check_exclude={
            name: _strings(value, f"check_exclude.{name}")
            for name, value in check_exclude.items()
        },
        line_limit_exceptions=_counts(data.get("line_limit_exceptions", {}),
                                      "line_limit_exceptions"),
        baseline={
            name: _counts(value, f"baseline.{name}")
            for name, value in baseline.items()
        },
        forbidden=_forbidden(data.get("forbidden", [])),
        stub_include_dirs=_strings(headers.get("stub_include_dirs", []),
                                   "headers.stub_include_dirs"),
        header_skip=_table(headers.get("skip", {}), "headers.skip"),
        tests={
            name: _command(value, f"tests.{name}")
            for name, value in tests.items()
        },
        build=_command(data.get("build", {}), "build"),
    )


def load(root: pathlib.Path) -> Config:
    """Reads the repository's xtask.toml.

    Raises:
        ConfigError: The file cannot be read or is not valid.
    """
    try:
        with open(root / FILE_NAME, "rb") as f:
            data = tomllib.load(f)
    except (OSError, tomllib.TOMLDecodeError) as e:
        raise ConfigError(f"cannot load {root / FILE_NAME}: {e}") from e
    return parse(data)


def find_root(start: pathlib.Path) -> pathlib.Path:
    """Returns the nearest directory at or above start holding xtask.toml.

    Raises:
        ConfigError: There is none.
    """
    for directory in (start, *start.parents):
        if (directory / FILE_NAME).is_file():
            return directory
    raise ConfigError(f"no {FILE_NAME} at or above {start}")
