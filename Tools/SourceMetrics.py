"""Lexical source accounting for zOS. No compiler or third-party modules required.

Physical lines form a partition: code + comment-only + blank = total. A mixed
line belongs to code and is also recorded as an overlay, never added twice.
Inventory, lexing, ownership and presentation deliberately have separate jobs.
"""

from __future__ import annotations

import ast
import bisect
import csv
import io
import os
import re
import shlex
import subprocess
import tokenize
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict, dataclass, fields
from enum import IntFlag
from fnmatch import fnmatchcase
from pathlib import Path, PurePosixPath
from typing import Callable, Iterable, TextIO


SCHEMA_VERSION = 1
COUNT_POLICY = "physical-v1:blank-first;python-docstrings-as-comments;mixed-as-code"
EXCLUDED_DIRECTORIES = frozenset({
    ".git", ".zos", ".venv", "venv", "Output", "build", "dist",
    "__pycache__", "node_modules", "vendor", "third_party", "ThirdParty",
    ".pytest_cache", ".mypy_cache", ".ruff_cache", ".vscode", ".idea",
})
AREA_NAMES = {
    "kernel": "Kernel", "user": "Userspace", "boot": "Boot & firmware",
    "abi": "Shared ABI", "tooling": "Build & tooling", "other": "Other source",
}
AREA_ORDER = tuple(AREA_NAMES)


class Mark(IntFlag):
    CODE = 1
    COMMENT = 2
    DOCSTRING = 4


@dataclass(frozen=True, slots=True)
class Counts:
    code: int = 0
    comment: int = 0
    blank: int = 0
    mixed: int = 0
    docstrings: int = 0
    trailing_whitespace: int = 0
    tab_indented: int = 0
    bytes: int = 0
    max_columns: int = 0

    def __post_init__(self) -> None:
        if any(type(value) is not int or value < 0 for value in asdict(self).values()):
            raise ValueError("counts must be nonnegative integers")
        if self.mixed > self.code or self.docstrings > self.comment + self.mixed:
            raise ValueError("comment overlays cannot exceed their owning lines")
        if self.trailing_whitespace > self.total or self.tab_indented > self.total:
            raise ValueError("whitespace overlays cannot exceed physical lines")

    @property
    def total(self) -> int:
        return self.code + self.comment + self.blank

    @property
    def comment_touched(self) -> int:
        return self.comment + self.mixed

    def __add__(self, other: Counts) -> Counts:
        if not isinstance(other, Counts):
            return NotImplemented
        values = {field.name: getattr(self, field.name) + getattr(other, field.name)
                  for field in fields(self)}
        values["max_columns"] = max(self.max_columns, other.max_columns)
        return Counts(**values)

    def to_dict(self) -> dict[str, int]:
        return {**asdict(self), "total": self.total}

    @classmethod
    def from_dict(cls, data: dict[str, object]) -> Counts:
        if not isinstance(data, dict):
            raise ValueError("invalid count record")
        names = {field.name for field in fields(cls)}
        if set(data) != names | {"total"}:
            raise ValueError("incompatible count fields")
        result = cls(**{name: data[name] for name in names})
        if type(data["total"]) is not int or data["total"] != result.total:
            raise ValueError("snapshot totals do not reconcile")
        return result


def sum_counts(values: Iterable[Counts]) -> Counts:
    result = Counts()
    for value in values:
        result += value
    return result


class LineMap:
    """Paint token spans onto physical lines without confusing strings with comments."""

    def __init__(self, text: str) -> None:
        self.text = text
        self.lines = text.split("\n")
        if self.lines[-1] == "":
            self.lines.pop()  # A terminal newline terminates a line; it adds no line.
        self.starts = [0]
        self.starts.extend(match.end() for match in re.finditer("\n", text))
        self.marks = bytearray(len(self.lines))

    def offset(self, position: tuple[int, int]) -> int:
        row, column = position
        return self.starts[min(row - 1, len(self.starts) - 1)] + column

    def paint(self, start: int, end: int, mark: Mark) -> None:
        if end <= start:
            return
        first = bisect.bisect_right(self.starts, start) - 1
        last = min(bisect.bisect_left(self.starts, end), len(self.lines))
        for row in range(first, last):
            left = max(start, self.starts[row])
            right = min(end, self.starts[row] + len(self.lines[row]))
            if self.text[left:right].strip():
                self.marks[row] |= mark

    def counts(self, byte_count: int) -> Counts:
        code = comment = blank = mixed = docs = trailing = tabs = widest = 0
        for line, mark in zip(self.lines, self.marks):
            line = line.removesuffix("\r")
            widest = max(widest, len(line.expandtabs(4)))
            trailing += bool(line) and line[-1] in " \t"
            indent = line[:len(line) - len(line.lstrip(" \t"))]
            tabs += "\t" in indent
            if not line.strip():
                blank += 1
            elif mark & Mark.CODE or not mark:
                code += 1
                mixed += bool(mark & Mark.COMMENT)
                docs += bool(mark & Mark.DOCSTRING)
            else:
                comment += 1
                docs += bool(mark & Mark.DOCSTRING)
        return Counts(code, comment, blank, mixed, docs, trailing, tabs, byte_count, widest)


class SplicedText:
    """C translation-phase line splicing, with a map back to physical source.

    Both sides of a split comment delimiter still belong to that comment. Raw
    string terminators are searched in the original source, where splices in a
    raw string's contents must not manufacture a terminator.
    """

    def __init__(self, source: str) -> None:
        chunks: list[str] = []
        self.logical_breaks: list[int] = []
        self.original_ends: list[int] = []
        self.removed: list[int] = [0]
        previous = 0
        removed = 0
        for match in re.finditer(r"\\\n", source):
            chunks.append(source[previous:match.start()])
            self.logical_breaks.append(match.start() - removed)
            removed += match.end() - match.start()
            self.removed.append(removed)
            self.original_ends.append(match.end())
            previous = match.end()
        chunks.append(source[previous:])
        self.text = "".join(chunks)

    def original(self, position: int, *, end: bool = False) -> int:
        locate = bisect.bisect_left if end else bisect.bisect_right
        return position + self.removed[locate(self.logical_breaks, position)]

    def logical(self, position: int) -> int:
        return position - self.removed[bisect.bisect_right(self.original_ends, position)]


CPP_TOKEN = re.compile(
    r'(?P<raw>(?:u8|u|U|L)?R"(?P<delimiter>[^\s()\\]{0,16})\()'
    r'|(?P<comment>//|/\*)|(?P<quote>[\'"])'
    r"|(?P<number>(?:[0-9]|\.[0-9])(?:[A-Za-z0-9_.]|'[A-Za-z0-9_]|(?<=[eEpP])[+-])*)"
)


def quoted_end(text: str, start: int) -> int:
    quote = text[start]
    cursor = start + 1
    while cursor < len(text):
        if text[cursor] == "\\":
            cursor += 2
        elif text[cursor] == quote:
            return cursor + 1
        else:
            cursor += 1
    raise ValueError("unterminated quoted literal")


def scan_c(source: str, lines: LineMap, *, hash_comments: bool = False,
           semicolon_comments: bool = False) -> None:
    spliced = SplicedText(source)
    text = spliced.text
    pattern = CPP_TOKEN
    markers = ("#" if hash_comments else "") + (";" if semicolon_comments else "")
    if markers:
        pattern = re.compile(CPP_TOKEN.pattern + r"|(?P<hash>[" + re.escape(markers) + r"])")

    def paint(start: int, end: int, mark: Mark) -> None:
        lines.paint(spliced.original(start), spliced.original(end, end=True), mark)

    cursor = 0
    while match := pattern.search(text, cursor):
        paint(cursor, match.start(), Mark.CODE)
        start = match.start()
        if match.lastgroup == "raw":
            closing = ")" + match.group("delimiter") + '"'
            original_body = spliced.original(match.end())
            found = source.find(closing, original_body)
            if found < 0:
                raise ValueError("unterminated C++ raw string")
            end = spliced.logical(found + len(closing))
            mark = Mark.CODE
        elif match.group("comment") == "/*":
            found = text.find("*/", match.end())
            if found < 0:
                raise ValueError("unterminated block comment")
            end, mark = found + 2, Mark.COMMENT
        elif match.group("comment") == "//" or match.lastgroup == "hash":
            found = text.find("\n", match.end())
            end, mark = (len(text) if found < 0 else found), Mark.COMMENT
        elif match.lastgroup == "quote":
            end, mark = quoted_end(text, start), Mark.CODE
        else:
            end, mark = match.end(), Mark.CODE
        paint(start, end, mark)
        cursor = end
    paint(cursor, len(text), Mark.CODE)


def python_docstrings(source: str, lines: LineMap) -> tuple[tuple[int, int], ...]:
    try:
        tree = ast.parse(source)
    except SyntaxError:
        return ()  # Lexically valid in-progress Python is still countable.

    def offset(row: int, byte_column: int) -> int:
        line = lines.lines[row - 1]
        column = len(line.encode("utf-8")[:byte_column].decode("utf-8"))
        return lines.offset((row, column))

    result = []
    for node in ast.walk(tree):
        if not isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)):
            continue
        if not node.body:
            continue
        first = node.body[0]
        if isinstance(first, ast.Expr) and isinstance(first.value, ast.Constant) and isinstance(first.value.value, str):
            result.append((offset(first.lineno, first.col_offset),
                           offset(first.end_lineno, first.end_col_offset)))
    return tuple(result)


def scan_python(source: str, lines: LineMap) -> None:
    docs = python_docstrings(source, lines)
    ignored = {tokenize.ENCODING, tokenize.ENDMARKER, tokenize.INDENT,
               tokenize.DEDENT, tokenize.NEWLINE, tokenize.NL}
    for token in tokenize.generate_tokens(io.StringIO(source).readline):
        if token.type in ignored or not token.string.strip():
            continue
        start, end = lines.offset(token.start), lines.offset(token.end)
        if token.type == tokenize.COMMENT:
            mark = Mark.COMMENT
        elif any(left <= start and end <= right for left, right in docs):
            mark = Mark.COMMENT | Mark.DOCSTRING
        else:
            mark = Mark.CODE
        if token.type == tokenize.ERRORTOKEN:
            raise ValueError(f"invalid Python token at line {token.start[0]}")
        lines.paint(start, end, mark)


HEREDOC = re.compile(r'''<<(?P<tabs>-)?[ \t]*(?P<word>(?:[^\s|&;()<>'"\\]|\\[^\n]|'[^'\n]*'|"[^"\n]*")+)''')


def scan_shell(source: str, lines: LineMap) -> None:
    """Shell-aware lexical accounting, including quoted and tab-stripped heredocs.

    Heredoc bodies are shell program data, even when their content resembles a
    comment in an embedded language. This is not an evaluator for Bash expansion.
    """
    contexts = ["shell"]
    pending: list[tuple[str, bool]] = []
    heredocs: list[tuple[str, bool]] = []
    for row, line in enumerate(lines.lines):
        start = lines.starts[row]
        if heredocs:
            lines.paint(start, start + len(line), Mark.CODE)
            delimiter, tabs = heredocs[0]
            if (line.lstrip("\t") if tabs else line) == delimiter:
                heredocs.pop(0)
            continue
        cursor = 0
        continued = False
        while cursor < len(line):
            char = line[cursor]
            context = contexts[-1]
            if context == "single":
                if char == "'":
                    contexts.pop()
                cursor += 1
                continue
            if char == "\\":
                continued = cursor == len(line) - 1
                cursor += 2
                continue
            if (context == "double" and char == '"') or (context == "backtick" and char == "`"):
                contexts.pop()
                cursor += 1
                continue
            if line.startswith("$((", cursor):
                contexts.append("arithmetic")
                cursor += 3
                continue
            if line.startswith("$(", cursor):
                contexts.append("substitution")
                cursor += 2
                continue
            if line.startswith("${", cursor):
                contexts.append("parameter")
                cursor += 2
                continue
            if char == "`":
                contexts.append("backtick")
            elif char == '"':
                contexts.append("double")
            elif context == "double":
                pass
            elif char == "'":
                contexts.append("single")
            elif context == "parameter":
                if char == "}":
                    contexts.pop()
            elif context == "arithmetic" and line.startswith("))", cursor):
                contexts.pop()
                cursor += 2
                continue
            elif char == "(":
                contexts.append("arithmetic-group" if context.startswith("arithmetic") else "group")
            elif char == ")" and context in {"substitution", "group", "arithmetic-group"}:
                contexts.pop()
            elif context.startswith("arithmetic"):
                pass
            elif char == "#" and (cursor == 0 or line[cursor - 1].isspace() or line[cursor - 1] in ";|&()<>"):
                lines.paint(start, start + cursor, Mark.CODE)
                lines.paint(start + cursor, start + len(line), Mark.COMMENT)
                break
            elif line.startswith("<<", cursor) and not line.startswith("<<<", cursor) and (cursor == 0 or line[cursor - 1] != "<"):
                if match := HEREDOC.match(line, cursor):
                    words = shlex.split(match.group("word"), comments=False)
                    pending.append((words[0] if words else "", bool(match.group("tabs"))))
                    cursor = match.end()
                    continue
            cursor += 1
        else:
            lines.paint(start, start + len(line), Mark.CODE)
        if pending and contexts[-1] in {"shell", "substitution", "group", "backtick"} and not continued:
            heredocs.extend(pending)
            pending.clear()
    if heredocs or pending or any(context in {"single", "double", "backtick", "parameter", "arithmetic", "substitution"} for context in contexts):
        raise ValueError("unterminated shell quote or heredoc")


@dataclass(frozen=True, slots=True)
class Language:
    key: str
    name: str
    scanner: Callable[[str, LineMap], None]


LANGUAGES = {
    "cpp": Language("cpp", "C++", scan_c),
    "c": Language("c", "C", scan_c),
    "python": Language("python", "Python / SCons", scan_python),
    "shell": Language("shell", "Shell", scan_shell),
    "linker": Language("linker", "Linker scripts", lambda text, lines: scan_c(text, lines, hash_comments=True)),
    "assembly": Language("assembly", "Assembly", lambda text, lines: scan_c(text, lines, hash_comments=True)),
}
EXTENSIONS = {
    ".cpp": "cpp", ".cc": "cpp", ".cxx": "cpp", ".hpp": "cpp", ".hh": "cpp", ".hxx": "cpp",
    ".h": "c", ".c": "c", ".py": "python", ".sh": "shell", ".bash": "shell",
    ".ld": "linker", ".lds": "linker", ".s": "assembly", ".asm": "assembly",
}


def language_for(path: PurePosixPath) -> Language | None:
    key = "python" if path.name in {"SConstruct", "SConscript"} else EXTENSIONS.get(path.suffix.lower())
    return LANGUAGES.get(key)


def ownership(path: PurePosixPath) -> tuple[str, tuple[str, ...]]:
    """Build definitions belong to tooling, regardless of their target directory."""
    parts = path.parts
    if path.name in {"SConstruct", "SConscript"}:
        return "tooling", ("Build definitions", *parts[:-1])
    if parts[0] == "BuildSystem" or path.name == "Build.py":
        return "tooling", ("Build system", *parts[1:-1])
    if parts[0] == "Tools":
        return "tooling", ("Developer tools", *parts[1:-1])
    for directory, area in (("Kernel", "kernel"), ("User", "user"), ("Boot", "boot"), ("ABI", "abi")):
        if parts[0] == directory:
            sections = parts[1:-1]
            fallback = {"kernel": "Core & linking", "user": "Common", "boot": "Shared protocol", "abi": "Contracts"}[area]
            return area, sections or (fallback,)
    return "other", parts[:-1] or ("Root",)


@dataclass(frozen=True, slots=True)
class FileMetrics:
    path: str
    language: str
    area: str
    sections: tuple[str, ...]
    counts: Counts

    def to_dict(self) -> dict[str, object]:
        return {"path": self.path, "language": self.language, "area": self.area,
                "sections": list(self.sections), "counts": self.counts.to_dict()}


@dataclass(frozen=True, slots=True)
class Omission:
    path: str
    reason: str


@dataclass(frozen=True, slots=True)
class Group:
    name: str
    counts: Counts
    files: int
    children: tuple[Group, ...] = ()


def group_files(files: Iterable[FileMetrics], key: Callable[[FileMetrics], tuple[str, ...]]) -> tuple[Group, ...]:
    buckets: dict[str, list[tuple[tuple[str, ...], FileMetrics]]] = {}
    for file in files:
        path = key(file)
        buckets.setdefault(path[0], []).append((path[1:], file))

    def build(name: str, items: list[tuple[tuple[str, ...], FileMetrics]]) -> Group:
        children: dict[str, list[tuple[tuple[str, ...], FileMetrics]]] = {}
        for path, file in items:
            if path:
                children.setdefault(path[0], []).append((path[1:], file))
        return Group(name, sum_counts(file.counts for _, file in items), len(items),
                     tuple(build(child, values) for child, values in children.items()))

    return tuple(build(name, values) for name, values in buckets.items())


@dataclass(frozen=True, slots=True)
class Selection:
    areas: tuple[str, ...] = ()
    languages: tuple[str, ...] = ()
    excludes: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, list[str]]:
        return {key: list(value) for key, value in asdict(self).items()}


@dataclass(frozen=True, slots=True)
class Report:
    project: str
    revision: str | None
    branch: str | None
    dirty: bool
    inventory: str
    selection: Selection
    files: tuple[FileMetrics, ...]
    documents: tuple[tuple[str, int], ...]
    omissions: tuple[Omission, ...]
    errors: tuple[Omission, ...]

    @property
    def counts(self) -> Counts:
        return sum_counts(file.counts for file in self.files)

    def to_dict(self) -> dict[str, object]:
        return {
            "schema_version": SCHEMA_VERSION, "count_policy": COUNT_POLICY,
            "project": self.project,
            "repository": {"revision": self.revision, "branch": self.branch,
                           "dirty": self.dirty, "inventory": self.inventory},
            "selection": self.selection.to_dict(), "totals": self.counts.to_dict(),
            "files": [file.to_dict() for file in self.files],
            "documents": [{"path": path, "lines": count} for path, count in self.documents],
            "omissions": [asdict(item) for item in self.omissions],
            "errors": [asdict(item) for item in self.errors],
        }


def git(root: Path, *arguments: str) -> str | None:
    try:
        result = subprocess.run(["git", "-C", str(root), *arguments], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, check=True, timeout=15)
    except (OSError, subprocess.SubprocessError):
        return None
    return result.stdout.decode("utf-8", errors="surrogateescape")


def inventory(root: Path) -> tuple[list[str], str]:
    git_root = git(root, "rev-parse", "--show-toplevel")
    if git_root and Path(git_root.strip()).resolve() == root:
        listing = git(root, "ls-files", "--cached", "--others", "--exclude-standard", "-z")
        if listing is not None:
            return sorted(set(filter(None, listing.split("\0")))), "git"
    paths: list[str] = []

    def on_error(error: OSError) -> None:
        raise error  # An unreadable subtree must not look like an empty subtree.

    for directory, subdirectories, names in os.walk(root, followlinks=False, onerror=on_error):
        subdirectories[:] = sorted(name for name in subdirectories
                                  if name not in EXCLUDED_DIRECTORIES
                                  and not (Path(directory) / name).is_symlink())
        paths.extend((Path(directory) / name).relative_to(root).as_posix() for name in sorted(names))
    return sorted(paths), "filesystem"


def scan_file(root: Path, path: str) -> FileMetrics:
    source_path = PurePosixPath(path)
    language = language_for(source_path)
    if language is None:
        raise ValueError("unsupported source language")
    raw = (root / path).read_bytes()
    if b"\0" in raw:
        raise ValueError("NUL byte in source; binary files are not countable")
    source = raw.decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    lines = LineMap(source)
    if language.key == "assembly" and source_path.suffix.lower() == ".asm":
        scan_c(source, lines, semicolon_comments=True)
    else:
        language.scanner(source, lines)
    area, sections = ownership(source_path)
    return FileMetrics(path, language.key, area, sections, lines.counts(len(raw)))


def collect(root: Path, selection: Selection = Selection(), workers: int = 0) -> Report:
    root = root.resolve()
    if not root.is_dir():
        raise ValueError(f"repository directory does not exist: {root}")
    candidates, mode = inventory(root)
    sources: list[str] = []
    documents: list[tuple[str, int]] = []
    omissions: list[Omission] = []
    errors: list[Omission] = []
    for name in candidates:
        path = PurePosixPath(name)
        local = root / name
        if any(part in EXCLUDED_DIRECTORIES for part in path.parts[:-1]):
            omissions.append(Omission(name, "generated / external"))
        elif local.is_symlink() or any(parent.is_symlink() for parent in local.parents if parent != root):
            omissions.append(Omission(name, "symbolic link"))
        elif not local.is_file():
            omissions.append(Omission(name, "missing / non-file"))
        elif any(fnmatchcase(name, pattern) for pattern in selection.excludes):
            omissions.append(Omission(name, "excluded by pattern"))
        elif language_for(path) is None:
            if path.suffix.lower() in {".md", ".rst"}:
                try:
                    raw = local.read_text(encoding="utf-8-sig")
                    documents.append((name, len(raw.splitlines())))
                except (OSError, UnicodeError) as error:
                    errors.append(Omission(name, str(error)))
            else:
                omissions.append(Omission(name, "not recognized source"))
        elif selection.areas and ownership(path)[0] not in selection.areas:
            omissions.append(Omission(name, "area filter"))
        elif selection.languages and language_for(path).key not in selection.languages:
            omissions.append(Omission(name, "language filter"))
        else:
            sources.append(name)

    def scan(name: str) -> FileMetrics | Omission:
        try:
            return scan_file(root, name)
        except (OSError, UnicodeError, ValueError, tokenize.TokenError, IndentationError) as error:
            return Omission(name, str(error))

    metrics: list[FileMetrics] = []
    worker_count = workers or min(8, (os.cpu_count() or 1) + 2)
    with ThreadPoolExecutor(max_workers=worker_count, thread_name_prefix="source-atlas") as executor:
        for result in executor.map(scan, sources):
            if isinstance(result, FileMetrics):
                metrics.append(result)
            else:
                errors.append(result)
    revision = git(root, "rev-parse", "--short=8", "HEAD") if mode == "git" else None
    branch = git(root, "symbolic-ref", "--quiet", "--short", "HEAD") if mode == "git" else None
    status = git(root, "status", "--porcelain", "--untracked-files=normal") if mode == "git" else None
    return Report(root.name, revision.strip() if revision else None, branch.strip() if branch else None,
                  bool(status), mode, selection, tuple(metrics), tuple(documents),
                  tuple(omissions), tuple(errors))


@dataclass(frozen=True, slots=True)
class Change:
    path: str
    kind: str
    code: int
    comment: int
    blank: int

    @property
    def total(self) -> int:
        return self.code + self.comment + self.blank


@dataclass(frozen=True, slots=True)
class Comparison:
    before: Counts
    after: Counts
    changes: tuple[Change, ...]

    def to_dict(self) -> dict[str, object]:
        return {"before": self.before.to_dict(), "after": self.after.to_dict(),
                "delta": {key: getattr(self.after, key) - getattr(self.before, key)
                          for key in ("code", "comment", "blank")},
                "changes": [asdict(change) for change in self.changes]}


def compare(report: Report, snapshot: object) -> Comparison:
    if not isinstance(snapshot, dict) or snapshot.get("schema_version") != SCHEMA_VERSION or snapshot.get("count_policy") != COUNT_POLICY:
        raise ValueError("snapshot uses an incompatible schema or counting policy")
    if snapshot.get("selection") != report.selection.to_dict():
        raise ValueError("snapshot uses different area, language or exclusion filters")
    if report.errors or snapshot.get("errors"):
        raise ValueError("cannot compare incomplete scans")
    old: dict[str, Counts] = {}
    try:
        for item in snapshot["files"]:
            path = item["path"]
            if not isinstance(path, str) or path in old:
                raise ValueError("snapshot has invalid or duplicate paths")
            old[path] = Counts.from_dict(item["counts"])
        before = Counts.from_dict(snapshot["totals"])
    except (KeyError, TypeError) as error:
        raise ValueError("snapshot is missing valid file records") from error
    if sum_counts(old.values()) != before:
        raise ValueError("snapshot file counts do not reconcile with its totals")
    current = {file.path: file.counts for file in report.files}
    changes = []
    for path in sorted(old.keys() | current.keys()):
        left, right = old.get(path, Counts()), current.get(path, Counts())
        if left == right and (path in old) == (path in current):
            continue
        kind = "added" if path not in old else "removed" if path not in current else "changed"
        changes.append(Change(path, kind, right.code - left.code, right.comment - left.comment, right.blank - left.blank))
    return Comparison(before, report.counts, tuple(changes))


def write_csv(report: Report, stream: TextIO) -> None:
    writer = csv.writer(stream, lineterminator="\n")
    names = tuple(Counts().to_dict())
    writer.writerow(("path", "area", "language", *names))
    for file in report.files:
        # Source paths can be arbitrary. Prevent spreadsheet formula execution.
        safe_path = "'" + file.path if file.path.startswith(("=", "+", "-", "@", "\t", "\r")) else file.path
        writer.writerow((safe_path, file.area, file.language, *file.counts.to_dict().values()))


def omission_summary(report: Report) -> dict[str, int]:
    return dict(sorted(Counter(item.reason for item in report.omissions).items()))
