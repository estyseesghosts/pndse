"""The checks that read C: unbraced bodies, own header first, guards."""

from __future__ import annotations

from collections.abc import Sequence
import pathlib
import posixpath

from xtask import baseline
from xtask import ctokens
from xtask import files
from xtask import report


def _after_parens(tokens: Sequence[ctokens.Token], start: int) -> int | None:
    """Returns the index after the parenthesized group at start, if any."""
    if start >= len(tokens) or tokens[start].text != "(":
        return None
    depth = 0
    for index in range(start, len(tokens)):
        if tokens[index].text == "(":
            depth += 1
        elif tokens[index].text == ")":
            depth -= 1
            if not depth:
                return index + 1
    return None


def unbraced_lines(tokens: Sequence[ctokens.Token]) -> list[tuple[int, str]]:
    """Returns (line, keyword) for each control body without braces."""
    found = []
    braces: list[bool] = []  # One per open brace: is it a do body?
    open_do: list[int] = []  # Brace depth of each unbraced do.
    do_body = False
    do_tail = None  # Index of the while that closes a braced do.
    for index, token in enumerate(tokens):
        text = token.text
        if text == "{":
            braces.append(do_body)
            do_body = False
        elif text == "}":
            if braces and braces.pop():
                do_tail = index + 1
        elif text in ("if", "for", "while"):
            if text == "while":
                if index == do_tail:
                    continue
                if open_do and open_do[-1] == len(braces):
                    open_do.pop()
                    continue
            body = _after_parens(tokens, index + 1)
            if body is not None and body < len(tokens):
                if tokens[body].text != "{":
                    found.append((token.line, text))
        elif text in ("do", "else") and index + 1 < len(tokens):
            following = tokens[index + 1].text
            if following == "{":
                do_body = text == "do"
            elif text != "else" or following != "if":
                found.append((token.line, text))
                if text == "do":
                    open_do.append(len(braces))
    return found


def check_unbraced(context: files.Context) -> report.Result:
    """Every if, for, while, do and else body is braced."""
    checked = context.selected("unbraced", ".c", ".h")
    found = {}
    for path in checked:
        source = ctokens.tokenize(context.read(path))
        lines = unbraced_lines(source.code)
        for directive in source.directives:
            if directive and directive[0].text == "define":
                lines += unbraced_lines(directive[1:])
        if lines:
            found[path] = [
                report.Finding(path, f"unbraced {keyword} body", line)
                for line, keyword in sorted(lines)
            ]
    return baseline.apply(context, "unbraced", found, checked)


def _first_include(source: ctokens.Source) -> tuple[str, int] | None:
    for directive in source.directives:
        if len(directive) > 1 and directive[0].text == "include":
            operand = directive[1].text
            if operand == "<":
                operand = "".join(t.text for t in directive[1:])
            return operand.strip('"<>'), directive[1].line
    return None


def _own_header(context: files.Context, path: str,
                headers: set[str]) -> str | None:
    """Returns the header belonging to a .c file, if there is one."""
    stem = pathlib.PurePosixPath(path).with_suffix(".h")
    if stem.as_posix() in headers:
        return stem.as_posix()
    for directory in context.config.include_dirs:
        candidate = posixpath.join(directory, stem.name)
        parent = posixpath.dirname(directory)
        # Only an include/ directory beside the source's own tree counts.
        if candidate in headers and path.startswith(parent + "/"):
            return candidate
    return None


def check_own_header(context: files.Context) -> report.Result:
    """A .c file with a matching header includes it first."""
    headers = set(context.scope("own-header", ".h"))
    checked = []
    found = {}
    changed = context.changed
    for path in context.scope("own-header", ".c"):
        header = _own_header(context, path, headers)
        if changed is not None and path not in context.selected(
                "own-header", ".c") and header not in changed:
            continue
        checked.append(path)
        if header is None:
            continue
        name = posixpath.basename(header)
        first = _first_include(ctokens.tokenize(context.read(path)))
        if first is None or posixpath.basename(first[0]) != name:
            line = None if first is None else first[1]
            found[path] = [
                report.Finding(path, f"{name} is not the first #include", line)
            ]
    return baseline.apply(context, "own-header", found, checked)


def has_guard(source: ctokens.Source) -> bool:
    """Tells whether a header cannot be included twice by accident."""
    directives = [[t.text for t in d] for d in source.directives if d]
    if ["pragma", "once"] in directives:
        return True
    if len(directives) < 3:
        return False
    first, second = directives[0], directives[1]
    if first[0] == "ifndef" and len(first) == 2:
        name = first[1]
    elif first[:3] == ["if", "!", "defined"]:
        name = "".join(t for t in first[3:] if t not in "()")
    else:
        return False
    if second[:2] != ["define", name] or directives[-1][0] != "endif":
        return False
    # The guard must enclose everything, not close early or leave code out.
    depth = 0
    for index, directive in enumerate(directives):
        if directive[0] in ("if", "ifdef", "ifndef"):
            depth += 1
        elif directive[0] == "endif":
            depth -= 1
            if not depth and index != len(directives) - 1:
                return False
    start = source.directives[0][0].line
    end = source.directives[-1][0].line
    return all(start < token.line < end for token in source.code)


def check_guards(context: files.Context) -> report.Result:
    """Every header has an include guard."""
    return report.from_findings("guards", [
        report.Finding(path, "no include guard around the whole header")
        for path in context.selected("guards", ".h")
        if not has_guard(ctokens.tokenize(context.read(path)))
    ])
