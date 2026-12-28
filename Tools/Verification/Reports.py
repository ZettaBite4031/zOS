"""Durable run directories, streamed transcripts and structured results."""
from __future__ import annotations

from contextlib import contextmanager, ExitStack
from dataclasses import asdict
from datetime import datetime
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import tempfile
from typing import Iterator, Callable

from .Model import Outcome, Status, Task


def atomic_text(path: Path, text: str) -> None:
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(text)
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
    try:
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def git_value(root: Path, *arguments: str) -> str | None:
    try:
        return subprocess.check_output(["git", *arguments], cwd=root, stderr=subprocess.DEVNULL,
                                       text=True, timeout=3).strip()
    except (OSError, subprocess.SubprocessError):
        return None


class Reports:
    def __init__(self, root: Path, directory: Path, args, tasks: tuple[Task, ...]) -> None:
        self.started = datetime.now().astimezone()
        directory.mkdir(parents=True, exist_ok=True)
        base = self.started.strftime("%Y%m%d-%H%M%S") + "-" + args.mode
        for index in range(10000):
            path = directory / (base if index == 0 else f"{base}-{index:03d}")
            try:
                path.mkdir()
                break
            except FileExistsError:
                continue
        else:
            raise OSError("could not allocate a unique verification directory")
        self.path = path
        self.tasks = tasks
        self.results: dict[str, Outcome] = {}
        self.commands: dict[str, tuple[str, ...]] = {}
        self.active: str | None = None
        dirty = git_value(root, "status", "--porcelain")
        self.metadata = {
            "schema": 1, "mode": args.mode, "started": self.started.isoformat(),
            "commit": git_value(root, "rev-parse", "HEAD"),
            "dirty": bool(dirty) if dirty is not None else None,
            "host": platform.platform(), "python": platform.python_version(),
            "options": vars(args).copy(),
        }
        self.transcript = self.path / "Verification.log"
        self.transcript.write_text(f"zOS verification / {args.mode}\nStarted: {self.started.isoformat()}\n", encoding="utf-8")
        atomic_text(directory / "Latest.txt", self.path.name + "\n")
        self.snapshot()

    @contextmanager
    def capture(self, task: Task, mirror: Path | None = None) -> Iterator[Callable[[bytes], None]]:
        path = self.path / task.log
        path.parent.mkdir(parents=True, exist_ok=True)
        with ExitStack() as stack:
            output = stack.enter_context(path.open("wb"))
            transcript = stack.enter_context(self.transcript.open("ab"))
            copies = [output, transcript]
            if mirror is not None and mirror.resolve() != path.resolve():
                mirror.parent.mkdir(parents=True, exist_ok=True)
                copies.append(stack.enter_context(mirror.open("wb")))
            transcript.write(f"\n--- {task.key} ---\n".encode())
            transcript.flush()
            def write(chunk: bytes) -> None:
                for stream in copies:
                    stream.write(chunk)
                    stream.flush()
            yield write

    def command(self, task: Task, command: tuple[str, ...]) -> None:
        self.commands[task.key] = command
        with self.transcript.open("a", encoding="utf-8") as stream:
            stream.write(f"$ {shlex.join(command)}\n")
        self.snapshot()

    def begin(self, task: Task) -> None:
        self.active = task.key
        self.snapshot()

    def record(self, task: Task, outcome: Outcome) -> None:
        self.results[task.key] = outcome
        self.active = None
        with self.transcript.open("a", encoding="utf-8") as stream:
            stream.write(f"\n{outcome.status.value}: {task.key} ({outcome.seconds:.2f}s) — {outcome.reason}\n")
        self.snapshot()

    def snapshot(self, finished: bool = False, cancelled: bool = False) -> None:
        entries = []
        for task in self.tasks:
            outcome = self.results.get(task.key)
            entries.append({"key": task.key, "section": task.section, "name": task.name,
                            "log": task.log if (self.path / task.log).exists() else None,
                            "command": self.commands.get(task.key, task.command),
                            "boot": asdict(task.boot) if task.boot else None,
                            "requires": task.requires,
                            "result": asdict(outcome) if outcome else None,
                            "state": outcome.status.value if outcome else "RUN" if self.active == task.key else "WAIT"})
        counts = {status.value: sum(result.status == status for result in self.results.values()) for status in Status}
        verdict = "RUNNING" if not finished else (
            "CANCELLED" if cancelled or counts["STOP"] else "FAIL" if counts["FAIL"] or counts["TIME"] or counts["SKIP"] or len(self.results) != len(self.tasks) else "PASS")
        payload = {**self.metadata, "verdict": verdict, "counts": counts, "tasks": entries,
                   "finished": datetime.now().astimezone().isoformat() if finished else None}
        environment = self.path / "Host/Environment.json"
        if environment.is_file():
            try:
                payload["environment"] = json.loads(environment.read_text(encoding="utf-8"))
            except (OSError, ValueError):
                pass
        atomic_text(self.path / "Results.json", json.dumps(payload, indent=2, default=str, ensure_ascii=True) + "\n")
        lines = [f"zOS / Verification — {self.metadata['mode']}", f"Commit: {self.metadata['commit'] or 'unknown'}",
                 f"Result: {verdict}", f"Started: {self.metadata['started']}",
                 " · ".join(f"{name} {count}" for name, count in counts.items()), ""]
        for task in self.tasks:
            result = self.results.get(task.key)
            if result:
                lines.append(f"{result.status.value:<5} {task.key:<44} {result.seconds:8.2f}s  {result.reason}")
                if result.missing:
                    lines.extend(f"      Missing: {marker}" for marker in result.missing)
            else:
                lines.append(f"{'RUN' if self.active == task.key else 'WAIT':<5} {task.key}")
        lines.append(f"\nLogs: {self.path}")
        atomic_text(self.path / "Summary.txt", "\n".join(lines) + "\n")
