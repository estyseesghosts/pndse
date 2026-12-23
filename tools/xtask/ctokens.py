"""A small C tokenizer: enough to see statements, braces and directives."""

from __future__ import annotations

import dataclasses
import re


@dataclasses.dataclass(frozen=True)
class Token:
    """A token and the line it starts on."""

    text: str
    line: int


@dataclasses.dataclass(frozen=True)
class Source:
    """A tokenized translation unit.

    Attributes:
        code: The tokens outside preprocessor directives.
        directives: One token list per directive, without the leading ``#``.
    """

    code: list[Token]
    directives: list[list[Token]]


_LEXEME = re.compile(
    r"""
    (?P<comment>//(?:\\\n|[^\n])*|/\*.*?(?:\*/|\Z))
  | (?P<string>(?:u8|[uUL])?(?:"(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?))
  | (?P<splice>\\\n)
  | (?P<newline>\n)
  | (?P<space>[^\S\n]+)
  | (?P<word>\w+)
  | (?P<punct>.)
    """, re.VERBOSE | re.DOTALL)


def tokenize(text: str) -> Source:
    """Splits C source into code tokens and directives, dropping comments."""
    code: list[Token] = []
    directives: list[list[Token]] = []
    directive: list[Token] | None = None
    line = 1
    at_line_start = True
    for match in _LEXEME.finditer(text):
        kind = match.lastgroup
        value = match.group()
        if kind == "newline":
            directive = None
            at_line_start = True
        elif kind in ("word", "string", "punct"):
            if at_line_start and value == "#":
                directive = []
                directives.append(directive)
            else:
                (code if directive is None else directive).append(
                    Token(value, line))
            at_line_start = False
        line += value.count("\n")
    return Source(code, directives)
