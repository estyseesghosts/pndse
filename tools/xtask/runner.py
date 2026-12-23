"""Runs the configured test suites and build."""

from __future__ import annotations

import os
import subprocess
import sys

from xtask import config as config_lib
from xtask import files
from xtask import report
from xtask import tools


def run_command(context: files.Context, name: str,
                command: config_lib.Command, capture: bool) -> report.Result:
    """Runs one configured command from the repository root.

    A command exiting 75 is reporting that it could not run.

    Args:
        context: The current run.
        name: The name to report.
        command: What to run; ``python`` means this interpreter.
        capture: Collect the output instead of streaming it.

    Returns:
        The command's result.
    """
    missing = [p for p in command.requires if tools.required(p) is None]
    if missing:
        return report.not_run(name, f"missing: {', '.join(missing)}")
    args = list(command.command)
    if args[0] in ("python", "python3"):
        args[0] = sys.executable
    if not capture:
        print(f"== {name}: {' '.join(command.command)}", flush=True)
    try:
        result = subprocess.run(
            args,
            cwd=context.root,
            check=False,
            stdout=subprocess.PIPE if capture else None,
            stderr=subprocess.STDOUT if capture else None,
            text=True,
            errors="replace",
            env=dict(os.environ, XTASK_JOBS=str(context.jobs)))
    except FileNotFoundError:
        return report.not_run(name, f"missing: {args[0]}")
    output = result.stdout or ""
    if result.returncode == report.EXIT_MISSING_TOOL:
        outcome = report.not_run(name, "the command could not run here")
    elif result.returncode:
        outcome = report.from_findings(name, [
            report.Finding(".", f"exited with status {result.returncode}")
        ])
    else:
        outcome = report.from_findings(name, [])
    outcome.output = output
    return outcome


def run_tests(context: files.Context, suites: list[str],
              capture: bool) -> list[report.Result]:
    """Runs the named suites, or all of them.

    Raises:
        config_lib.ConfigError: A suite is unknown or has no command.
    """
    configured = context.config.tests
    if not configured:
        raise config_lib.ConfigError("no test suites are configured")
    results = []
    for name in suites or configured:
        if name not in configured or not configured[name].command:
            raise config_lib.ConfigError(f"no test command for {name!r}")
        results.append(run_command(context, name, configured[name], capture))
    return results


def run_build(context: files.Context, capture: bool) -> report.Result:
    """Runs the configured build; the caller checks that there is one."""
    return run_command(context, "build", context.config.build, capture)
