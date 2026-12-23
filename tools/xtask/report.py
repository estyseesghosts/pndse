"""Check results, exit codes and the two output formats."""

from __future__ import annotations

from collections.abc import Iterable, Sequence
import dataclasses
import json

PASS = "pass"
FAIL = "FAIL"
NOT_RUN = "NOT RUN"
NOT_APPLICABLE = "n/a"

EXIT_OK = 0
EXIT_FINDINGS = 1
EXIT_USAGE = 2
EXIT_MISSING_TOOL = 75


@dataclasses.dataclass(frozen=True)
class Finding:
    """One thing wrong, at a file and optionally a line."""

    path: str
    message: str
    line: int | None = None

    def __str__(self) -> str:
        where = self.path if self.line is None else f"{self.path}:{self.line}"
        return f"{where}: {self.message}"


@dataclasses.dataclass
class Result:
    """The outcome of one check, test suite or build."""

    name: str
    status: str
    findings: list[Finding] = dataclasses.field(default_factory=list)
    notes: list[str] = dataclasses.field(default_factory=list)
    output: str = ""


def from_findings(name: str,
                  findings: Iterable[Finding],
                  notes: Iterable[str] = ()) -> Result:
    """Returns a result that fails exactly when there are findings."""
    found = sorted(findings, key=lambda f: (f.path, f.line or 0, f.message))
    return Result(name, FAIL if found else PASS, found, list(notes))


def not_run(name: str, reason: str) -> Result:
    """Returns the result of a check whose tool is missing."""
    return Result(name, NOT_RUN, notes=[reason])


def exit_code(results: Iterable[Result]) -> int:
    """Returns the process exit code: findings outrank missing tools."""
    statuses = {result.status for result in results}
    if FAIL in statuses:
        return EXIT_FINDINGS
    if NOT_RUN in statuses:
        return EXIT_MISSING_TOOL
    return EXIT_OK


def render_text(results: Sequence[Result]) -> str:
    """Returns the human-readable report."""
    lines = []
    for result in results:
        count = f" ({len(result.findings)})" if result.findings else ""
        lines.append(f"{result.status:8} {result.name}{count}")
        lines += [f"    {finding}" for finding in result.findings]
        lines += [f"    note: {note}" for note in result.notes]
    return "\n".join(lines)


def render_json(command: str, results: Sequence[Result]) -> str:
    """Returns the report as one JSON object."""
    return json.dumps(
        {
            "command": command,
            "exit_code": exit_code(results),
            "results": [dataclasses.asdict(result) for result in results],
        },
        indent=2)
