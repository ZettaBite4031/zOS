#!/usr/bin/env python3
"""A dependency-free, terminal-native source atlas for zOS.

Run: python3 Tools/SourceAtlas.py
     python3 Tools/SourceAtlas.py --area kernel --depth 3
     python3 Tools/SourceAtlas.py --format json > before.json
     python3 Tools/SourceAtlas.py --compare before.json
"""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import shutil
import sys
import textwrap
import unicodedata
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence, TextIO

from SourceMetrics import (
    AREA_NAMES, AREA_ORDER, EXCLUDED_DIRECTORIES, LANGUAGES, Comparison, Counts,
    Group, Report, Selection, collect, compare, group_files,
    omission_summary, write_csv,
)


VERSION = "1.0"
ANSI = re.compile(r"\x1b\[[0-9;]*m")
PALETTE = {
    "ink": (226, 232, 244), "muted": (137, 153, 176), "line": (65, 85, 111),
    "code": (100, 222, 199), "comment": (189, 162, 246), "blank": (102, 126, 158),
    "kernel": (104, 203, 245), "user": (189, 162, 246), "boot": (242, 190, 112),
    "abi": (238, 155, 189), "tooling": (127, 167, 238), "other": (137, 153, 176),
    "warning": (242, 190, 112),
}


def clean(text: object) -> str:
    """Untrusted filenames and Git metadata must never emit terminal controls."""
    return "".join(character if not unicodedata.category(character).startswith("C") else "?"
                   for character in str(text))


def columns(text: str) -> int:
    return sum(0 if unicodedata.combining(char) else 2 if unicodedata.east_asian_width(char) in {"W", "F"} else 1
               for char in ANSI.sub("", text))


def fit(text: object, width: int, *, right: bool = False, ascii_only: bool = False) -> str:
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


def percent(value: int, total: int) -> str:
    return f"{100 * value / total:.1f}%" if total else "0.0%"


def human_bytes(value: int) -> str:
    for unit in ("B", "KiB", "MiB", "GiB"):
        if value < 1024 or unit == "GiB":
            return f"{value:,.0f} {unit}" if unit == "B" else f"{value:,.1f} {unit}"
        value /= 1024
    raise AssertionError("unreachable")


def apportion(values: Sequence[int], width: int) -> tuple[int, ...]:
    """Largest-remainder allocation makes stacked bars fill their width exactly."""
    total = sum(values)
    if total == 0:
        return (0,) * len(values)
    quotas = [value * width / total for value in values]
    sizes = [math.floor(quota) for quota in quotas]
    order = sorted(range(len(values)), key=lambda i: (quotas[i] - sizes[i], values[i], -i), reverse=True)
    for index in order[:width - sum(sizes)]:
        sizes[index] += 1
    return tuple(sizes)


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

    def bar(self, counts: Counts, width: int) -> str:
        values = (counts.code, counts.comment, counts.blank)
        sizes = apportion(values, width)
        symbols = ("=", "+", ".") if self.ascii_only or not self.color else ("━", "━", "━")
        if not self.ascii_only and not self.color:
            symbols = ("━", "┄", "·")
        if not sum(values):
            return self.paint(("." if self.ascii_only else "·") * width, "line")
        return "".join(self.paint(symbol * size, role)
                       for size, symbol, role in zip(sizes, symbols, ("code", "comment", "blank")))


class Dashboard:
    """Small responsive layout engine; emitted lines never exceed the viewport."""

    def __init__(self, report: Report, theme: Theme, width: int, *, depth: int = 2,
                 top: int = 5, sort: str = "code", files: bool = False,
                 audit: bool = False, compact: bool = False,
                 percentages: bool = False,
                 comparison: Comparison | None = None) -> None:
        self.report = report
        self.counts = report.counts
        self.theme = theme
        self.width = width
        self.inner = width - 4
        self.depth = depth
        self.top = top
        self.sort = sort
        self.files = files
        self.audit = audit
        self.compact = compact
        self.percentages = percentages
        self.comparison = comparison
        self.output: list[str] = []
        self.section_number = 0

    def line(self, value: str = "") -> None:
        if columns(value) > self.width:
            raise ValueError(f"layout overflow ({columns(value)} > {self.width})")
        self.output.append(value.rstrip())

    def prose(self, text: str, role: str = "muted", indent: int = 2) -> None:
        text = clean(text)
        if self.theme.ascii_only:
            text = text.encode("ascii", errors="replace").decode("ascii")
        # Wrap by display columns, including wide filenames, without cutting ANSI.
        remaining = text
        while remaining:
            fragment = ""
            for character in remaining:
                if columns(fragment + character) > self.width - indent:
                    break
                fragment += character
            if len(fragment) < len(remaining) and " " in fragment:
                fragment = fragment.rsplit(" ", 1)[0]
            if not fragment:
                fragment = remaining[0]
            self.line(" " * indent + self.theme.paint(fragment, role))
            remaining = remaining[len(fragment):].lstrip()

    def section(self, name: str, detail: str = "") -> None:
        self.section_number += 1
        self.line()
        title = f"{self.section_number:02d}  {name.upper()}"
        spare = self.inner - len(title) - len(detail) - 3
        if detail and spare >= 3:
            content = (self.theme.paint(title, "ink", bold=True) + "  " +
                       self.theme.paint(self.theme.rule * spare + " " + detail, "muted"))
        else:
            content = self.theme.paint(title, "ink", bold=True)
        self.line("  " + content)
        if detail and spare < 3:
            self.prose(detail)
        self.line()

    def header(self) -> None:
        theme = self.theme
        left, right, vertical = ("+", "+", "|") if theme.ascii_only else ("╭", "╮", "│")
        lower_left, lower_right = ("+", "+") if theme.ascii_only else ("╰", "╯")
        self.line(theme.paint(left + theme.rule * (self.width - 2) + right, "line"))
        title = "zOS  /  SOURCE ATLAS"
        meta = self.report.revision or "source export"
        if self.report.branch:
            meta = clean(self.report.branch) + " / " + meta
        if self.report.dirty:
            meta += " / working tree"
        available = self.width - len(title) - 8
        if available >= 18:
            content = (theme.paint(title, "kernel", bold=True) + " " * 2 +
                       theme.cell(meta, self.width - len(title) - 8, "muted", right=True))
        else:
            content = theme.cell(title, self.width - 6, "kernel", bold=True)
        self.line(theme.paint(vertical, "line") + "  " + content + "  " + theme.paint(vertical, "line"))
        subtitle = "The shape of a system, one line at a time."
        self.line(theme.paint(vertical, "line") + "  " + theme.cell(subtitle, self.width - 6, "muted") + "  " + theme.paint(vertical, "line"))
        self.line(theme.paint(lower_left + theme.rule * (self.width - 2) + lower_right, "line"))
        self.line()
        scope = ", ".join(AREA_NAMES[key] for key in self.report.selection.areas) or "all source"
        self.prose(theme.dot.join((f"{len(self.report.files):,} source files", human_bytes(self.counts.bytes),
                                  f"{len({file.language for file in self.report.files})} languages", scope)))
        if self.report.errors:
            self.prose(f"INCOMPLETE SCAN: {len(self.report.errors)} file(s) could not be counted; totals exclude them.", "warning")
        if not self.report.files:
            self.prose("No recognized source files match this selection.", "warning")
        self.line()
        cards = (("PHYSICAL LINES", self.counts.total, "100% of source", "ink"),
                 ("CODE", self.counts.code, percent(self.counts.code, self.counts.total) + " of lines", "code"),
                 ("COMMENT ONLY", self.counts.comment, percent(self.counts.comment, self.counts.total) + " of lines", "comment"),
                 ("BLANK", self.counts.blank, percent(self.counts.blank, self.counts.total) + " of lines", "blank"))
        per_row = 4 if self.width >= 96 else 2
        cell_width = (self.inner - (per_row - 1) * 3) // per_row
        for start in range(0, 4, per_row):
            row = cards[start:start + per_row]
            self.line("  " + "   ".join(theme.cell(f"{value:,}", cell_width, role, bold=True) for _, value, _, role in row))
            self.line("  " + "   ".join(theme.cell(label, cell_width, "muted") for label, _, _, _ in row))
            self.line("  " + "   ".join(theme.cell(note, cell_width, role) for _, _, note, role in row))
            self.line()
        self.line("  " + theme.bar(self.counts, self.inner))
        symbols = ("=", "+", ".") if theme.ascii_only or not theme.color else ("━", "━", "━")
        if not theme.ascii_only and not theme.color:
            symbols = ("━", "┄", "·")
        legend = "    ".join(theme.paint(symbol + " " + name, role)
                             for symbol, name, role in zip(symbols, ("code", "comment-only", "blank"), ("code", "comment", "blank")))
        self.line("  " + legend)

    def sort_key(self, group: Group) -> tuple[object, ...]:
        if self.sort == "name":
            return (group.name.casefold(),)
        return (-getattr(group.counts, "total" if self.sort == "lines" else "code"), group.name.casefold())

    def table(self, rows: Sequence[tuple[str, Counts, int, str, bool]]) -> None:
        theme = self.theme
        total = self.counts.code
        if self.width < 76:
            for name, counts, file_count, role, major in rows:
                label_width = self.inner - 9
                self.line("  " + theme.cell(name, label_width, role, bold=major) + " " +
                          theme.cell(percent(counts.code, total), 8, role, right=True))
                if self.percentages:
                    self.prose(f"{percent(counts.code, counts.total)} code / {percent(counts.comment, counts.total)} comment / "
                               f"{percent(counts.blank, counts.total)} blank", indent=4)
                else:
                    self.prose(f"{counts.code:,} code / {counts.comment:,} comment / {counts.blank:,} blank", indent=4)
                self.prose(f"{file_count:,} files / {counts.total:,} lines", indent=4)
            return

        digits = max(6, len(f"{self.counts.total:,}"))
        show_total = self.width >= 102
        show_mix = self.width >= 116
        specs = [("Files", max(5, len(f"{len(self.report.files):,}"))),
                 ("Code", digits), ("Comment", max(7, digits)), ("Blank", digits)]
        if self.percentages:
            specs[1:4] = [("Code %", 7), ("Comment %", 9), ("Blank %", 7)]
        if show_total:
            specs.append(("Lines", digits))
        specs.append(("Share" if self.percentages else "Code %", 7))
        if show_mix:
            specs.append(("Composition", 12))
        label_width = self.inner - sum(width for _, width in specs) - len(specs) * 2
        self.line("  " + theme.cell("Component", label_width, "muted") + "  " +
                  "  ".join(theme.cell(name, width, "muted", right=name != "Composition") for name, width in specs))
        self.line("  " + theme.paint(theme.rule * self.inner, "line"))
        for name, counts, file_count, role, major in rows:
            values = [f"{file_count:,}", f"{counts.code:,}", f"{counts.comment:,}", f"{counts.blank:,}"]
            if self.percentages:
                values[1:4] = [percent(value, counts.total) for value in (counts.code, counts.comment, counts.blank)]
            if show_total:
                values.append(f"{counts.total:,}")
            values.append(percent(counts.code, total))
            formatted = [theme.cell(value, width, role if major else "muted", right=True, bold=major)
                         for value, (_, width) in zip(values, specs)]
            if show_mix:
                formatted.append(theme.bar(counts, 12))
            self.line("  " + theme.cell(name, label_width, role if major else "muted", bold=major) + "  " + "  ".join(formatted))

    def ownership(self) -> None:
        detail = "Share = selected code; other % = row lines" if self.percentages else "Code % = share of selected code"
        self.section("Ownership", detail)
        groups = group_files(self.report.files, lambda file: (file.area, *file.sections))
        by_area = {group.name: group for group in groups}
        rows: list[tuple[str, Counts, int, str, bool]] = []

        def descend(group: Group, role: str, level: int, prefix: str = "") -> None:
            children = sorted(group.children, key=self.sort_key)
            for index, child in enumerate(children):
                last = index == len(children) - 1
                connector = "+- " if self.theme.ascii_only else "└─ " if last else "├─ "
                rows.append(("  " + prefix + connector + child.name, child.counts, child.files, role, False))
                if level < self.depth:
                    continuation = "   " if last else "|  " if self.theme.ascii_only else "│  "
                    descend(child, role, level + 1, prefix + continuation)

        for area in AREA_ORDER:
            if area not in by_area:
                continue
            group = by_area[area]
            rows.append((AREA_NAMES[area], group.counts, group.files, area, True))
            if self.depth > 1:
                descend(group, area, 2)
        self.table(rows)

    def languages(self) -> None:
        self.section("Languages", "Includes headers and build scripts")
        groups = group_files(self.report.files, lambda file: (file.language,))
        self.table([(LANGUAGES[group.name].name, group.counts, group.files, "ink", True)
                    for group in sorted(groups, key=self.sort_key)])

    def ranked_files(self) -> None:
        if not self.top and not self.files:
            return
        files = sorted(self.report.files, key=lambda file: (
            (file.path.casefold(),) if self.sort == "name" else
            (-getattr(file.counts, "total" if self.sort == "lines" else "code"), file.path.casefold())))
        if not self.files:
            files = files[:self.top]
        title = "File ledger" if self.files else f"Largest files / top {len(files)}"
        detail = "sorted by " + {"code": "code lines", "lines": "physical lines", "name": "path"}[self.sort]
        self.section(title, detail)
        for index, file in enumerate(files, 1):
            counts = file.counts
            if self.width >= 88:
                reserve = 32
                path_width = self.inner - reserve
                self.line("  " + self.theme.cell(f"{index:02d}", 3, "muted") +
                          self.theme.cell(file.path, path_width - 3, file.area) + "  " +
                          self.theme.cell(f"{counts.code:,}", 8, "ink", right=True, bold=True) + " " +
                          self.theme.cell("code", 4, "muted") + "  " + self.theme.bar(counts, 15))
            else:
                self.prose(f"{index:02d}  {file.path}", file.area)
                self.prose(f"{counts.code:,} code / {counts.comment:,} comment / {counts.blank:,} blank", indent=6)

    def annotations(self) -> None:
        self.section("Reading the source", "Overlays; these do not add to the total")
        items = (
            ("Lines with any comment", f"{self.counts.comment_touched:,}", percent(self.counts.comment_touched, self.counts.total) + " of all lines"),
            ("Code with inline comments", f"{self.counts.mixed:,}", percent(self.counts.mixed, self.counts.code) + " of code lines"),
            ("Python docstring lines", f"{self.counts.docstrings:,}", "counted as comments"),
            ("Trailing whitespace", f"{self.counts.trailing_whitespace:,}", "includes whitespace-only lines"),
            ("Tab-indented lines", f"{self.counts.tab_indented:,}", "leading indentation only"),
        )
        for label, value, note in items:
            if self.width >= 88:
                self.line("  " + self.theme.cell(label, 28, "muted") + self.theme.cell(value, 10, "ink", right=True) +
                          "   " + self.theme.cell(note, self.inner - 41, "muted"))
            else:
                self.prose(f"{label}: {value} ({note})")

    def changes(self) -> None:
        if self.comparison is None:
            return
        comparison = self.comparison
        self.section("Since the snapshot", "Same counting policy and filters")
        pieces = []
        for name in ("code", "comment", "blank", "total"):
            delta = getattr(comparison.after, name) - getattr(comparison.before, name)
            pieces.append(f"{delta:+,} {name if name != 'total' else 'physical'}")
        self.prose(self.theme.dot.join(pieces), "ink")
        kinds = {kind: sum(change.kind == kind for change in comparison.changes) for kind in ("added", "removed", "changed")}
        self.prose(" / ".join(f"{count} {kind}" for kind, count in kinds.items()))
        for change in sorted(comparison.changes, key=lambda item: (-abs(item.code), -abs(item.total), item.path))[:self.top]:
            self.prose(f"{change.kind:7} {change.code:+,} code / {change.total:+,} lines / {change.path}")

    def coverage(self) -> None:
        if self.audit:
            self.section("Inventory audit", self.report.inventory + " discovery")
            for name, count in omission_summary(self.report).items():
                self.prose(f"{count:,} / {name}")
            for path, count in self.report.documents:
                self.prose(f"document / {count:,} lines / {path}")
            for omission in self.report.omissions:
                self.prose(f"skip / {omission.reason} / {omission.path}")
            self.prose("Always excluded directories: " + ", ".join(sorted(EXCLUDED_DIRECTORIES)))
        if self.report.errors:
            self.section("Scan errors", "Exit status 1; these files are missing from totals")
            for error in self.report.errors:
                self.prose(error.path + ": " + error.reason, "warning")
        self.line()
        self.line("  " + self.theme.paint(self.theme.rule * self.inner, "line"))
        docs = sum(count for _, count in self.report.documents)
        self.prose(f"{len(self.report.documents):,} documents / {docs:,} lines kept separate from source. "
                   f"{len(self.report.omissions):,} other candidates omitted; --audit explains why.")
        inventory_note = ("Git tracked + nonignored untracked files." if self.report.inventory == "git" else
                          "Filesystem inventory; .gitignore rules are unavailable in this export.")
        self.prose(inventory_note + " Generated outputs, local toolchains and external code are excluded.")
        self.prose("Physical lines = code + comment-only + blank. Mixed lines belong to code. "
                   "Whitespace-only lines are blank, including inside comments and strings.")

    def render(self) -> str:
        self.header()
        self.ownership()
        self.languages()
        self.ranked_files()
        if not self.compact:
            self.annotations()
        self.changes()
        self.coverage()
        return "\n".join(self.output) + "\n"


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="zOS Source Atlas — precise source accounting, beautifully presented.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=textwrap.dedent("""\
            examples:
              python3 Tools/SourceAtlas.py
              python3 Tools/SourceAtlas.py --area kernel,user --depth 3
              python3 Tools/SourceAtlas.py --compact --width 90
              python3 Tools/SourceAtlas.py --files --sort lines
              python3 Tools/SourceAtlas.py --snapshot .zos/source-before.json
              python3 Tools/SourceAtlas.py --compare .zos/source-before.json
              python3 Tools/SourceAtlas.py --format json > /tmp/source.json

            Zero dependencies. Python 3.10+. Physical lines, not statements or complexity.
            C/C++, Python/SCons, shell, linker scripts and assembly are recognized.
        """))
    parser.add_argument("--version", action="version", version=f"Source Atlas {VERSION}")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1], metavar="PATH", help="repository root (default: this tool's repository)")
    parser.add_argument("--area", action="append", default=[], metavar="LIST", help="comma-separated: " + ", ".join(AREA_ORDER))
    parser.add_argument("--language", action="append", default=[], metavar="LIST", help="comma-separated: " + ", ".join(LANGUAGES))
    parser.add_argument("--exclude", action="append", default=[], metavar="GLOB", help="exclude a root-relative path glob; repeatable")
    parser.add_argument("--depth", type=int, default=2, metavar="N", help="ownership tree depth (default: 2)")
    parser.add_argument("--top", type=int, default=5, metavar="N", help="number of largest files and snapshot changes (default: 5)")
    parser.add_argument("--files", action="store_true", help="show the full file ledger")
    parser.add_argument("--percentages", action="store_true", help="show each component's code/comment/blank percentages instead of line counts")
    parser.add_argument("--compact", action="store_true", help="top-level ownership; hide file rankings and overlays")
    parser.add_argument("--sort", choices=("code", "lines", "name"), default="code", help="sort subsystems and files (default: code)")
    parser.add_argument("--audit", action="store_true", help="show documents and every omitted candidate")
    parser.add_argument("--format", choices=("text", "json", "csv"), default="text", help="output format (default: text)")
    parser.add_argument("--snapshot", type=Path, metavar="PATH", help="also save a JSON baseline for later comparison")
    parser.add_argument("--compare", type=Path, metavar="PATH", help="compare with a JSON report using the same filters")
    parser.add_argument("--width", type=int, metavar="N", help="dashboard width, 48–200 (default: terminal width, up to 132)")
    parser.add_argument("--color", choices=("auto", "always", "never"), default="auto", help="ANSI truecolor policy; auto honors NO_COLOR and TERM=dumb")
    parser.add_argument("--no-color", dest="color", action="store_const", const="never", help="alias for --color never")
    parser.add_argument("--ascii", action="store_true", help="use ASCII borders and bars")
    parser.add_argument("--workers", type=int, default=0, metavar="N", help="parallel file readers (default: auto, at most 8)")
    return parser


def selection_values(values: Sequence[str], allowed: Sequence[str], parser: argparse.ArgumentParser, name: str) -> tuple[str, ...]:
    selected = {item.strip() for value in values for item in value.split(",") if item.strip()}
    unknown = selected - set(allowed)
    if unknown:
        parser.error(f"unknown {name}: {', '.join(sorted(unknown))}")
    return tuple(key for key in allowed if key in selected)


def write_snapshot(path: Path, payload: dict[str, object]) -> None:
    """Replace a complete baseline atomically; never leave a half-written JSON file."""
    import tempfile

    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent,
                                         prefix=f".{path.name}.", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(payload, stream, ensure_ascii=True, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def run(arguments: Sequence[str] | None = None, stream: TextIO = sys.stdout) -> int:
    parser = make_parser()
    args = parser.parse_args(arguments)
    if args.depth < 1 or args.top < 0 or not 0 <= args.workers <= 64:
        parser.error("depth must be positive; top must be nonnegative; workers must be 0–64")
    if args.width is not None and not 48 <= args.width <= 200:
        parser.error("width must be between 48 and 200")
    if args.compact and args.files:
        parser.error("--compact and --files cannot be combined")
    if args.compare and args.format == "csv":
        parser.error("--compare requires text or JSON output")
    selection = Selection(selection_values(args.area, AREA_ORDER, parser, "area"),
                          selection_values(args.language, tuple(LANGUAGES), parser, "language"),
                          tuple(sorted(set(args.exclude))))
    report = collect(args.root, selection, args.workers)
    comparison = None
    if args.compare:
        with args.compare.open(encoding="utf-8") as baseline:
            comparison = compare(report, json.load(baseline))
    payload = report.to_dict()
    if args.snapshot:
        if report.errors:
            raise ValueError("refusing to save an incomplete scan as a baseline")
        write_snapshot(args.snapshot, payload)
    if args.format == "json":
        if comparison:
            payload["comparison"] = comparison.to_dict()
        json.dump(payload, stream, indent=2, ensure_ascii=True)
        stream.write("\n")
    elif args.format == "csv":
        write_csv(report, stream)
    else:
        tty = stream.isatty()
        color = args.color == "always" or (args.color == "auto" and tty and "NO_COLOR" not in os.environ and os.environ.get("TERM") != "dumb")
        encoding = getattr(stream, "encoding", None) or "utf-8"
        try:
            "╭─━…".encode(encoding)
            ascii_only = args.ascii
        except (LookupError, UnicodeError):
            ascii_only = True
        width = args.width or max(48, min(132, shutil.get_terminal_size(fallback=(112, 30)).columns))
        dashboard = Dashboard(report, Theme(color, ascii_only), width,
                              depth=1 if args.compact else args.depth, top=0 if args.compact else args.top,
                              sort=args.sort, files=args.files, audit=args.audit,
                              compact=args.compact, percentages=args.percentages, comparison=comparison)
        stream.write(dashboard.render())
    return 1 if report.errors else 0


def main() -> int:
    try:
        return run()
    except BrokenPipeError:
        # Avoid a second exception when Python flushes stdout during shutdown.
        sys.stdout = open(os.devnull, "w")
        return 0
    except KeyboardInterrupt:
        print("Source Atlas: interrupted.", file=sys.stderr)
        return 130
    except (OSError, ValueError) as error:
        print(f"Source Atlas: {clean(error)}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
