"""The checks that run a toolchain: formatting and standalone headers."""

from __future__ import annotations

from concurrent import futures
import os
import pathlib
import re
import subprocess
import tempfile

from xtask import baseline
from xtask import config as config_lib
from xtask import files
from xtask import report
from xtask import tools

_DIAGNOSTIC = re.compile(r"^.*?:(\d+):\d+: (?:error|warning): (.*)$")
# The 3DS's CPU, so that headers with ARM intrinsics compile as they ship.
_ARM_FLAGS = ("-std=gnu11", "-march=armv6k", "-mtune=mpcore",
              "-mfloat-abi=hard", "-D__3DS__")


def _formatted_files(context: files.Context, selected: bool) -> list[str]:
    if not (context.root / ".clang-format").is_file():
        raise config_lib.ConfigError("fmt is on but .clang-format is missing")
    pick = context.selected if selected else context.scope
    return pick("fmt", ".c", ".h")


def check_fmt(context: files.Context) -> report.Result:
    """Sources match .clang-format, as judged by the pinned clang-format."""
    program, description = tools.clang_format()
    if program is None:
        return report.not_run("fmt", description)
    checked = _formatted_files(context, selected=True)

    def violations(path: str) -> list[report.Finding]:
        result = subprocess.run(
            [program, "--dry-run", "--Werror", "--style=file", path],
            cwd=context.root,
            check=False,
            capture_output=True,
            text=True)
        matches = map(_DIAGNOSTIC.match, result.stderr.splitlines())
        found = [
            report.Finding(path, match.group(2), int(match.group(1)))
            for match in matches
            if match
        ]
        if result.returncode and not found:
            found = [report.Finding(path, result.stderr.strip())]
        return found

    with futures.ThreadPoolExecutor(context.jobs) as pool:
        results = zip(checked, pool.map(violations, checked))
        found = {path: listed for path, listed in results if listed}
    return baseline.apply(context, "fmt", found, checked)


def write_fmt(context: files.Context) -> report.Result:
    """Rewrites sources with the pinned clang-format."""
    program, description = tools.clang_format()
    if program is None:
        return report.not_run("fmt", description)
    paths = _formatted_files(context, selected=True)
    if paths:
        result = subprocess.run([program, "-i", "--style=file", *paths],
                                cwd=context.root,
                                check=False,
                                capture_output=True,
                                text=True)
        if result.returncode:
            return report.from_findings(
                "fmt", [report.Finding(".", result.stderr.strip())])
    return report.Result("fmt",
                         report.PASS,
                         notes=[f"formatted {len(paths)} files"])


def check_headers(context: files.Context) -> report.Result:
    """Every first-party header compiles as the only include of a unit."""
    compiler = tools.arm_gcc()
    if compiler is None:
        return report.not_run("headers", "arm-none-eabi-gcc not found")
    libctru = tools.libctru_include()
    if libctru is None:
        return report.not_run("headers", "libctru headers not found")
    skip = context.config.header_skip
    scope = context.scope("headers", ".h")
    # Any header can break the ones that include it.
    if context.changed is not None and not any(
            path.endswith(".h") or path == config_lib.FILE_NAME
            for path in context.changed):
        scope_to_compile = []
    else:
        scope_to_compile = [path for path in scope if path not in skip]
    flags = list(_ARM_FLAGS)
    for directory in context.config.include_dirs:
        flags += ["-I", str(context.root / directory)]
    flags += ["-isystem", str(libctru)]
    # Stand-ins for headers a port fetches; real ones are found first.
    for directory in context.config.stub_include_dirs:
        flags += ["-idirafter", str(context.root / directory)]

    with tempfile.TemporaryDirectory(prefix="xtask-headers-") as tmp:

        def compile_alone(numbered: tuple[int, str]) -> report.Finding | None:
            number, path = numbered
            unit = pathlib.Path(tmp, f"unit{number}.c")
            unit.write_text(f'#include "{(context.root / path).as_posix()}"\n',
                            encoding="utf-8")
            result = subprocess.run(
                [compiler, *flags, "-fsyntax-only",
                 str(unit)],
                cwd=context.root,
                check=False,
                capture_output=True,
                text=True,
                env=dict(os.environ, LC_ALL="C"))
            if not result.returncode:
                return None
            errors = [l for l in result.stderr.splitlines() if "error:" in l]
            detail = errors[0] if errors else result.stderr.strip()
            return report.Finding(path, f"does not compile alone: {detail}")

        with futures.ThreadPoolExecutor(context.jobs) as pool:
            found = list(pool.map(compile_alone, enumerate(scope_to_compile)))

    findings = [finding for finding in found if finding]
    findings += [
        report.Finding(path, "not a checked header; remove its headers.skip "
                       "entry") for path in skip if path not in scope
    ]
    notes = [f"skipped {path}: {reason}" for path, reason in skip.items()]
    return report.from_findings("headers", findings, notes)
