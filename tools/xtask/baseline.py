"""The shrink-only allowance for violations that predate a check."""

from __future__ import annotations

from collections.abc import Collection, Mapping, Sequence

from xtask import files
from xtask import report


def apply(
    context: files.Context,
    check: str,
    found: Mapping[str, Sequence[report.Finding]],
    checked: Collection[str],
) -> report.Result:
    """Turns per-file findings into a result, honouring the baseline.

    A file may have up to its listed number of violations. A listed file that
    is now clean, gone or outside the check fails until its entry is removed.

    Args:
        context: The current run.
        check: The check's name.
        found: Violations by path.
        checked: The paths this run looked at.

    Returns:
        The check's result.
    """
    allowed = context.config.baseline.get(check, {})
    scope = set(context.scope(check))
    findings = []
    notes = []
    suppressed = 0
    for path, violations in found.items():
        limit = allowed.get(path, 0)
        if len(violations) <= limit:
            suppressed += len(violations)
            continue
        findings += violations
        if limit:
            findings.append(
                report.Finding(
                    path, f"{len(violations)} violations, baseline allows "
                    f"{limit}"))
    for path, limit in allowed.items():
        count = len(found.get(path, ()))
        if path not in scope:
            findings.append(
                report.Finding(path, "not checked (missing or excluded); "
                               "remove its baseline entry"))
        elif path in checked and not count:
            findings.append(
                report.Finding(path, "now clean; remove its baseline entry"))
        elif path in checked and count < limit:
            notes.append(f"{path}: baseline {limit} can be lowered to {count}")
    if suppressed:
        notes.append(f"{suppressed} known violations allowed by the baseline")
    return report.from_findings(check, findings, notes)
