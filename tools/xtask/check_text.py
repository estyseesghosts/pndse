"""The checks that only need lines of text: length and forbidden patterns."""

from __future__ import annotations

import re

from xtask import config as config_lib
from xtask import files
from xtask import report


def check_line_limit(context: files.Context) -> report.Result:
    """No first-party source file is longer than the limit.

    Listed exceptions may not grow, and must be removed once within it.
    """
    limit = context.config.line_limit
    exceptions = context.config.line_limit_exceptions
    suffixes = (".c", ".h", ".py")
    findings = []
    notes = []
    for path in context.selected("line-limit", *suffixes):
        count = len(context.read(path).splitlines())
        allowed = exceptions.get(path)
        if allowed is None:
            if count > limit:
                findings.append(
                    report.Finding(path, f"{count} lines, limit {limit}"))
        elif count <= limit:
            findings.append(
                report.Finding(
                    path, f"{count} lines is within the limit; remove its "
                    "line_limit_exceptions entry"))
        elif count > allowed:
            findings.append(
                report.Finding(
                    path, f"{count} lines, its exception allows {allowed}"))
        elif count < allowed:
            notes.append(f"{path}: exception {allowed} can be lowered to "
                         f"{count}")
    scope = set(context.scope("line-limit", *suffixes))
    findings += [
        report.Finding(
            path, "not checked (missing or excluded); remove its "
            "line_limit_exceptions entry") for path in exceptions
        if path not in scope
    ]
    return report.from_findings("line-limit", findings, notes)


def _compile(expression: str) -> re.Pattern[str]:
    try:
        return re.compile(expression)
    except re.error as e:
        raise config_lib.ConfigError(
            f"bad regular expression {expression!r}: {e}") from e


def check_forbidden(context: files.Context) -> report.Result:
    """Configured patterns do not appear in the files they are banned from."""
    rules = [(_compile(rule.path), _compile(rule.pattern), rule.reason)
             for rule in context.config.forbidden]
    findings = []
    for path in context.selected("forbidden"):
        applying = [rule for rule in rules if rule[0].search(path)]
        if not applying:
            continue
        for number, line in enumerate(context.read(path).splitlines(), 1):
            findings += [
                report.Finding(path, reason, number)
                for _, pattern, reason in applying
                if pattern.search(line)
            ]
    return report.from_findings("forbidden", findings)
