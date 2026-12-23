"""Finds the external programs the checks need, and reports on them."""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import sys

from xtask import report

CLANG_FORMAT_VERSION = "18.1.8"
_DEVKITPRO = "/opt/devkitpro"


def version_of(program: str) -> str:
    """Returns the first line of ``program --version``, or an empty string."""
    try:
        result = subprocess.run([program, "--version"],
                                check=True,
                                capture_output=True,
                                text=True)
    except (OSError, subprocess.CalledProcessError):
        return ""
    return next(iter(result.stdout.splitlines()), "")


def clang_format() -> tuple[str | None, str]:
    """Finds clang-format of exactly the pinned version.

    CLANG_FORMAT, when set, is the only candidate.

    Returns:
        A tuple (path, description). The path is None when no candidate has
        the right version, and the description then says why.
    """
    override = os.environ.get("CLANG_FORMAT")
    names = [override] if override else ["clang-format", "clang-format-18"]
    seen = []
    for name in names:
        path = shutil.which(name)
        if path is None:
            continue
        line = version_of(path)
        match = re.search(r"version (\d+\.\d+\.\d+)", line)
        if match and match.group(1) == CLANG_FORMAT_VERSION:
            return path, line
        seen.append(f"{path} is {match.group(1) if match else 'unusable'}")
    return None, (f"clang-format {CLANG_FORMAT_VERSION} not found" +
                  (f" ({'; '.join(seen)})" if seen else ""))


def arm_gcc() -> str | None:
    """Returns devkitARM's compiler, or None.

    XTASK_ARM_GCC, when set, is the only candidate.
    """
    override = os.environ.get("XTASK_ARM_GCC")
    if override:
        return shutil.which(override)
    name = "arm-none-eabi-gcc"
    devkitarm = os.environ.get("DEVKITARM", f"{_DEVKITPRO}/devkitARM")
    return (shutil.which(name, path=os.path.join(devkitarm, "bin")) or
            shutil.which(name))


def libctru_include() -> pathlib.Path | None:
    """Returns libctru's include directory, or None."""
    override = os.environ.get("LIBCTRU_INCLUDE")
    devkitpro = os.environ.get("DEVKITPRO", _DEVKITPRO)
    path = pathlib.Path(override or f"{devkitpro}/libctru/include")
    return path if (path / "3ds.h").is_file() else None


def required(name: str) -> str | None:
    """Resolves a program a configured command requires.

    ``cc`` means the host compiler, which CC may override.
    """
    if name == "cc":
        name = os.environ.get("CC", "gcc")
    return shutil.which(name)


def doctor() -> list[report.Result]:
    """Returns one result per tool: present, or what its absence disables."""
    formatter, formatter_text = clang_format()
    compiler = arm_gcc()
    include = libctru_include()
    host = required("cc")
    git = shutil.which("git")
    jj = shutil.which("jj")
    rows = [
        ("python", sys.executable, sys.version.split()[0], ""),
        ("clang-format", formatter, formatter_text, "fmt"),
        ("arm-none-eabi-gcc", compiler, version_of(compiler or ""),
         "headers"),
        ("libctru", include, str(include), "headers"),
        ("host compiler", host, version_of(host or ""),
         "the host and sanitizer suites"),
        ("git", git, version_of(git or ""),
         "engine-sync, the host suite, --changed without jj"),
    ]
    results = []
    for name, found, detail, disables in rows:
        if found:
            results.append(report.Result(name, report.PASS, notes=[detail]))
        else:
            missing = detail if name == "clang-format" else "not found"
            results.append(
                report.not_run(name, f"{missing}; disables: {disables}"))
    # jj is optional: git answers --changed without it.
    results.append(
        report.Result("jj",
                      report.PASS if jj else report.NOT_APPLICABLE,
                      notes=[version_of(jj) if jj else "not found; optional"]))
    return results
