"""Finds first-party files, and the ones changed in the working copy."""

from __future__ import annotations

from collections.abc import Iterable
import dataclasses
import fnmatch
import os
import pathlib
import subprocess

from xtask import config as config_lib

_SKIPPED_DIRS = frozenset({"__pycache__", ".git", ".jj"})


def excluded(path: str, patterns: Iterable[str]) -> bool:
    """Tells whether a relative path is under, or matches, any pattern."""
    for pattern in patterns:
        prefix = pattern.rstrip("/")
        if path == prefix or path.startswith(prefix + "/"):
            return True
        if fnmatch.fnmatchcase(path, pattern):
            return True
    return False


def discover(root: pathlib.Path, config: config_lib.Config) -> list[str]:
    """Returns every first-party file as a sorted, relative POSIX path.

    Raises:
        config_lib.ConfigError: A configured source directory is missing.
    """
    found = []
    for directory in config.source_dirs:
        base = root / directory
        if not base.is_dir():
            raise config_lib.ConfigError(f"source directory {directory!r} "
                                         "does not exist")
        for parent, subdirs, names in os.walk(base):
            subdirs[:] = [d for d in subdirs if d not in _SKIPPED_DIRS]
            for name in names:
                path = pathlib.Path(parent, name).relative_to(root).as_posix()
                if not excluded(path, config.exclude):
                    found.append(path)
    return sorted(set(found))


def _output(root: pathlib.Path, *args: str) -> list[str]:
    try:
        result = subprocess.run(args,
                                cwd=root,
                                check=True,
                                capture_output=True,
                                text=True)
    except (OSError, subprocess.CalledProcessError) as e:
        detail = getattr(e, "stderr", "") or str(e)
        raise config_lib.ConfigError(
            f"--changed: {' '.join(args)} failed: {detail.strip()}") from e
    return [line for line in result.stdout.splitlines() if line]


def changed(root: pathlib.Path) -> set[str]:
    """Returns the changed paths, relative to the root.

    With jj that is the working-copy commit. Without it, as in CI, it is the
    difference from the pull request's base, else the uncommitted files, else
    (in CI, where the checkout is clean) the last commit.

    Raises:
        config_lib.ConfigError: The version control command failed.
    """
    if any((d / ".jj").is_dir() for d in (root, *root.parents)):
        return set(_output(root, "jj", "--no-pager", "diff", "--name-only"))
    diff = ("git", "diff", "--name-only", "--relative")
    base = os.environ.get("GITHUB_BASE_SHA") or os.environ.get("BASE_SHA")
    if base:
        return set(_output(root, *diff, base))
    paths = set(_output(root, *diff, "HEAD"))
    paths.update(
        _output(root, "git", "ls-files", "--others", "--exclude-standard"))
    if not paths and os.environ.get("CI") == "true":
        paths.update(_output(root, *diff, "HEAD^", "HEAD"))
    return paths


@dataclasses.dataclass(frozen=True)
class Context:
    """What a check needs to know about one run.

    Attributes:
        root: The repository root.
        config: The loaded configuration.
        jobs: How many subprocesses may run at once.
        all_files: Every first-party file.
        changed: The changed paths under --changed, otherwise None.
    """

    root: pathlib.Path
    config: config_lib.Config
    jobs: int
    all_files: tuple[str, ...]
    changed: frozenset[str] | None = None

    def scope(self, check: str, *suffixes: str) -> list[str]:
        """Returns the check's files, ignoring --changed."""
        skip = self.config.check_exclude.get(check, ())
        return [
            path for path in self.all_files
            if (not suffixes or path.endswith(suffixes)) and
            not excluded(path, skip)
        ]

    def selected(self, check: str, *suffixes: str) -> list[str]:
        """Returns the check's files that this run has to look at."""
        paths = self.scope(check, *suffixes)
        # A configuration change can change any verdict.
        if self.changed is None or config_lib.FILE_NAME in self.changed:
            return paths
        return [path for path in paths if path in self.changed]

    def read(self, path: str) -> str:
        """Returns a file's text, replacing undecodable bytes."""
        return (self.root / path).read_text(encoding="utf-8", errors="replace")
