"""Runs independent test cases in parallel, printing each one whole.

The work is in subprocesses, so threads are enough. Every case runs even
after one fails; the failures are counted and the first, in the order the
cases were given, is reported last.
"""

from __future__ import annotations

from collections.abc import Callable, Collection, Sequence
from concurrent import futures
import os
from pathlib import Path
import subprocess
from typing import TypeAlias

_MAX_DEFAULT_JOBS = 8

Log: TypeAlias = list[str]
Case: TypeAlias = tuple[str, Callable[[Log], None]]


def default_jobs() -> int:
    """Returns XTASK_JOBS, or the CPU count capped at 8."""
    configured = os.environ.get("XTASK_JOBS")
    if configured:
        return max(1, int(configured))
    return min(os.cpu_count() or 1, _MAX_DEFAULT_JOBS)


def run(log: Log,
        args: Sequence[object],
        cwd: Path,
        quiet: bool = False) -> subprocess.CompletedProcess[str]:
    """Runs a command that must succeed, buffering what it prints.

    Args:
        log: The case's buffered output.
        args: The program and its arguments.
        cwd: Where to run it.
        quiet: Leave the command line and standard output out of the log
            unless it fails, for callers that compare the output.

    Returns:
        The completed process.

    Raises:
        subprocess.CalledProcessError: The command failed; the command and
            all its output are in the log.
    """
    words = [str(a) for a in args]
    result = subprocess.run(words,
                            cwd=cwd,
                            check=False,
                            capture_output=True,
                            text=True,
                            errors="replace")
    show = not quiet or result.returncode != 0
    if show:
        log.append("+ " + " ".join(words))
    if show and result.stdout:
        log.append(result.stdout.rstrip("\n"))
    if result.stderr:
        log.append(result.stderr.rstrip("\n"))
    result.check_returncode()
    return result


def command(log: Log,
            args: Sequence[object],
            cwd: Path,
            quiet: bool = False) -> str:
    """Like run(), returning the standard output, stripped."""
    return run(log, args, cwd, quiet).stdout.strip()


def _run_one(case: Callable[[Log], None]) -> tuple[Log, str | None]:
    log: Log = []
    try:
        case(log)
    except subprocess.CalledProcessError as e:
        return log, f"{e.cmd[0]} exited with status {e.returncode}"
    except (AssertionError, OSError, SystemExit) as e:
        return log, str(e) or type(e).__name__
    return log, None


def run_cases(cases: Sequence[Case],
              label: str,
              jobs: int | None = None,
              start_first: Collection[str] = ()) -> None:
    """Runs the cases and prints their output in the order given.

    Args:
        cases: Named callables that append their output to the log they get
            and raise if they fail.
        label: What the cases are, for the failure summary.
        jobs: How many to run at once; default_jobs() if None.
        start_first: Names of slow cases to schedule before the others.

    Raises:
        SystemExit: At least one case failed. The message is the first
            failure's.
    """
    failures = []
    with futures.ThreadPoolExecutor(jobs or default_jobs()) as pool:
        ordered = sorted(cases, key=lambda case: case[0] not in start_first)
        pending = {name: pool.submit(_run_one, run) for name, run in ordered}
        for name, _ in cases:
            log, failure = pending[name].result()
            if failure is not None:
                log.append(f"FAIL case {name}: {failure}")
                failures.append((name, failure))
            if log:
                print("\n".join(log), flush=True)
    if failures:
        name, failure = failures[0]
        print(f"== {label}: {len(failures)} of {len(cases)} cases failed; "
              f"first failure: {name}", flush=True)
        raise SystemExit(failure)
