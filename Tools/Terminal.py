"""Shared terminal typography and palette for zOS host tools."""
from __future__ import annotations

import re
import unicodedata
from dataclasses import dataclass


ANSI = re.compile(r"\x1b\[[0-9;]*m")
PALETTE = {
    "ink": (226, 232, 244), "muted": (137, 153, 176), "line": (65, 85, 111),
    "code": (100, 222, 199), "comment": (189, 162, 246), "blank": (102, 126, 158),
    "kernel": (104, 203, 245), "user": (189, 162, 246), "boot": (242, 190, 112),
    "abi": (238, 155, 189), "tooling": (127, 167, 238), "other": (137, 153, 176),
    "warning": (242, 190, 112), "success": (100, 222, 199), "failure": (239, 125, 139),
}


def clean(text: object) -> str:
    """Untrusted filenames and Git metadata must never emit terminal controls."""
    return "".join(character if not unicodedata.category(character).startswith("C") else "?"
                   for character in str(text))


def columns(text: str) -> int:
    return sum(0 if unicodedata.combining(char) else 2 if unicodedata.east_asian_width(char) in {"W", "F"} else 1
               for char in ANSI.sub("", text))


def fit(text: object, width: int, *, right: bool = False, ascii_only: bool = False) -> str:
    if width <= 0:
        return ""
    value = clean(text)
    if ascii_only:
        value = value.encode("ascii", errors="replace").decode("ascii")
    if columns(value) > width:
        suffix = "..." if ascii_only and width >= 3 else "." if ascii_only else "…"
        remaining = max(0, width - columns(suffix))
        short = ""
        for char in value:
            if columns(short + char) > remaining:
                break
            short += char
        value = short + suffix
    padding = " " * max(0, width - columns(value))
    return padding + value if right else value + padding


@dataclass(frozen=True, slots=True)
class Theme:
    color: bool
    ascii_only: bool

    def paint(self, text: str, role: str = "ink", *, bold: bool = False) -> str:
        if not self.color or not text:
            return text
        red, green, blue = PALETTE[role]
        prefix = "1;" if bold else ""
        return f"\x1b[{prefix}38;2;{red};{green};{blue}m{text}\x1b[0m"

    def cell(self, text: object, width: int, role: str = "ink", *, right: bool = False,
             bold: bool = False) -> str:
        return self.paint(fit(text, width, right=right, ascii_only=self.ascii_only), role, bold=bold)

    @property
    def rule(self) -> str:
        return "-" if self.ascii_only else "─"

    @property
    def dot(self) -> str:
        return " / " if self.ascii_only else "  ·  "
