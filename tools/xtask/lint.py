"""The registry of static checks."""

from __future__ import annotations

from collections.abc import Callable
from typing import TypeAlias

from xtask import check_c
from xtask import check_text
from xtask import check_tools
from xtask import engine
from xtask import files
from xtask import report

_Check: TypeAlias = Callable[[files.Context], report.Result]

CHECKS: dict[str, _Check] = {
    "line-limit": check_text.check_line_limit,
    "fmt": check_tools.check_fmt,
    "unbraced": check_c.check_unbraced,
    "own-header": check_c.check_own_header,
    "headers": check_tools.check_headers,
    "guards": check_c.check_guards,
    "forbidden": check_text.check_forbidden,
    "engine-pin": engine.check_engine_pin,
}


def run(context: files.Context) -> list[report.Result]:
    """Runs every configured check, in the registry's order."""
    return [
        check(context)
        for name, check in CHECKS.items()
        if name in context.config.checks
    ]
