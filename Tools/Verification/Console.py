"""Source Atlas typography with one live status line and permanent results."""
from __future__ import annotations

from collections import deque
import os
import shutil
import sys
import time
from typing import TextIO

from Terminal import Theme, clean, fit
from .Boot import BootMonitor
from .Model import Outcome, Status, Task


ROLES = {
    Status.Passed: "success", Status.Failed: "failure", Status.Timeout: "warning",
    Status.Skipped: "muted", Status.Cancelled: "warning",
}


class Console:
    def __init__(self, args, total: int, stream: TextIO | None = None) -> None:
        stream = sys.stdout if stream is None else stream
        self.stream = stream
        self.total = total
        self.done = 0
        self.current: Task | None = None
        self.section = ""
        self.last_update = 0.0
        self.live = False
        self.verbose = args.verbose
        tty = stream.isatty() and os.environ.get("TERM") != "dumb"
        self.dynamic = tty and not args.plain and not args.verbose
        color = not args.plain and (args.color == "always" or
                (args.color == "auto" and tty and "NO_COLOR" not in os.environ))
        ascii_only = args.ascii or args.plain or not tty
        try:
            "╭─━…".encode(getattr(stream, "encoding", None) or "utf-8")
        except (LookupError, UnicodeError):
            ascii_only = True
        self.theme = Theme(color, ascii_only)
        self.tail: deque[str] = deque(maxlen=8)

    @property
    def width(self) -> int:
        # Leave one column unused to avoid the terminal auto-wrap boundary.
        return max(8, min(132, shutil.get_terminal_size(fallback=(112, 30)).columns - 1))

    def clear(self) -> None:
        if self.live:
            self.stream.write("\r\x1b[2K")
            self.stream.flush()
            self.live = False

    def line(self, text: str = "", role: str = "ink") -> None:
        self.clear()
        self.stream.write(self.theme.paint(fit(text, self.width, ascii_only=self.theme.ascii_only).rstrip(), role) + "\n")
        self.stream.flush()

    def path(self, label: str, path) -> None:
        self.clear()
        # Paths are not truncated; the terminal may wrap them naturally.
        text = clean(f"{label}: {path}")
        if self.theme.ascii_only:
            text = text.encode("ascii", errors="replace").decode("ascii")
        self.stream.write(self.theme.paint(text, "muted") + "\n")
        self.stream.flush()

    def header(self, args, path) -> None:
        theme = self.theme
        left, right, vertical = ("+", "+", "|") if theme.ascii_only else ("╭", "╮", "│")
        self.line(left + theme.rule * (self.width - 2) + right, "line")
        self.line(vertical + "  " + fit("zOS  /  VERIFICATION", self.width - 6, ascii_only=theme.ascii_only) + "  " + vertical, "kernel")
        left, right = ("+", "+") if theme.ascii_only else ("╰", "╯")
        self.line(left + theme.rule * (self.width - 2) + right, "line")
        self.line(f"  {args.mode}{theme.dot}{', '.join(args.configuration)}{theme.dot}{', '.join(args.tests)}{theme.dot}{args.jobs} jobs", "muted")
        self.path("  Logs", path)
        self.line()

    def begin(self, task: Task, pending: bool = True) -> None:
        self.current = task
        self.last_update = 0.0
        self.tail.clear()
        if task.section != self.section:
            self.section = task.section
            self.line()
            self.line(f"  {task.section.upper()} " + self.theme.rule * max(0, self.width - len(task.section) - 3), "tooling")
        if not self.dynamic and pending:
            self.line(f"  RUN   {task.name}", "kernel")

    def output(self, line: str) -> None:
        self.tail.append(line)
        if self.verbose:
            # Never forward arbitrary guest terminal controls.
            self.clear()
            text = clean(line)
            if self.theme.ascii_only:
                text = text.encode("ascii", errors="replace").decode("ascii")
            self.stream.write("      " + text + "\n")
            self.stream.flush()

    def progress(self, elapsed: float, monitor: BootMonitor | None) -> None:
        if not self.dynamic or self.current is None:
            return
        now = time.monotonic()
        if now - self.last_update < 0.14:
            return
        self.last_update = now
        detail = f" [{self.done + 1}/{self.total}]"
        if self.width >= 72:
            filled = (12 * self.done) // max(1, self.total)
            detail += " " + ("=" if self.theme.ascii_only else "━") * filled + ("." if self.theme.ascii_only else "┄") * (12 - filled)
        if monitor is not None:
            count, total = len(monitor.observed), len(monitor.required)
            if monitor.completed_at is not None:
                detail += f" runtime {max(0, now-monitor.completed_at):.1f}/{monitor.boot.observation:g}s"
            else:
                detail += f" {count}/{total} milestones"
            if self.width >= 100 and monitor.last:
                detail += " " + monitor.last.split("] ", 1)[-1]
        suffix = f" {elapsed:.1f}s"
        if self.width < 24:
            self.clear()
            self.stream.write(fit(f"RUN{suffix}", self.width, ascii_only=self.theme.ascii_only))
            self.stream.flush()
            self.live = True
            return
        name = fit(f"{self.current.name}{detail}", max(1, self.width - 8 - len(suffix)), ascii_only=self.theme.ascii_only)
        self.clear()
        self.stream.write(self.theme.paint("  RUN   ", "kernel", bold=True) + name + self.theme.paint(suffix, "muted"))
        self.stream.flush()
        self.live = True

    def end(self, task: Task, outcome: Outcome, log: str) -> None:
        self.clear()
        self.done += 1
        suffix = f"{outcome.seconds:7.2f}s"
        name = fit(task.name, max(1, self.width - 9 - len(suffix)), ascii_only=self.theme.ascii_only)
        row = self.theme.paint(f"  {outcome.status.value:<5} ", ROLES[outcome.status], bold=True)
        if self.width < 24:
            self.line(f"{outcome.status.value} {task.name}", ROLES[outcome.status])
        else:
            self.stream.write(row + name + " " + self.theme.paint(suffix, "muted") + "\n")
            self.stream.flush()
        if outcome.status != Status.Passed:
            self.line("      " + outcome.reason, ROLES[outcome.status])
            if outcome.status not in (Status.Skipped, Status.Cancelled):
                for line in list(self.tail)[-4:]:
                    self.line("      " + line, "muted")
                if outcome.missing:
                    self.line(f"      Missing milestones: {len(outcome.missing)}", "warning")
                self.path("      Log", log)
        self.current = None

    def summary(self, outcomes: list[Outcome], elapsed: float, path) -> None:
        self.clear()
        self.line()
        self.line(self.theme.rule * self.width, "line")
        counts = {status: sum(result.status == status for result in outcomes) for status in Status}
        passed = counts[Status.Passed]
        role = "success" if passed == self.total else "failure"
        verdict = "PASSED" if passed == self.total else "CANCELLED" if counts[Status.Cancelled] else "FAILED"
        self.line(f"  VERIFICATION {verdict}", role)
        self.line(f"  {passed}/{self.total} passed{self.theme.dot}{elapsed:.2f}s elapsed", "ink")
        self.line("  " + self.theme.dot.join(f"{count} {status.value.lower()}" for status, count in counts.items() if count), "muted")
        self.path("  Summary", path / "Summary.txt")
        self.path("  Complete log", path / "Verification.log")
