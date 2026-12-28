"""Streaming child-process execution with explicit boot and shutdown deadlines."""
from __future__ import annotations

import os
from pathlib import Path
import selectors
import signal
import subprocess
import time
from typing import Callable

from .Boot import BootMonitor
from .Model import Outcome, Status, Task


class Lines:
    """Keep partial lines across reads; raw bytes are logged separately."""
    Maximum = 65536

    def __init__(self, callback: Callable[[str], None]) -> None:
        self.callback = callback
        self.pending = bytearray()
        self.continued = False

    def feed(self, chunk: bytes, final: bool = False) -> None:
        self.pending.extend(chunk)
        while True:
            end = self.pending.find(b"\n")
            if end == -1:
                if len(self.pending) > self.Maximum:
                    self.emit(self.Maximum, truncated=True)
                    continue
                if final and self.pending:
                    self.emit(len(self.pending))
                break
            if end >= self.Maximum:
                self.emit(self.Maximum, truncated=True)
            else:
                self.emit(end + 1)

    def emit(self, length: int, truncated: bool = False) -> None:
        line = bytes(self.pending[:length]).decode("utf-8", errors="replace")
        del self.pending[:length]
        if self.continued:
            line = "[continued] " + line
        if truncated:
            line += " [truncated display]"
        self.continued = truncated
        self.callback(line.rstrip("\r\n"))


def send(process: subprocess.Popen, number: int) -> bool:
    try:
        os.killpg(process.pid, number)
        return True
    except ProcessLookupError:
        return False


def run_process(task: Task, command: tuple[str, ...], root: Path, timeout: float,
                write: Callable[[bytes], None], line: Callable[[str], None],
                progress: Callable[[float, BootMonitor | None], None]) -> Outcome:
    monitor = BootMonitor(task.boot) if task.boot is not None else None
    start = time.monotonic()
    process = subprocess.Popen(command, cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, start_new_session=True, bufsize=0,
                               env={**os.environ, "PYTHONUNBUFFERED": "1"})
    assert process.stdout is not None
    status, reason = Status.Failed, "child exited unexpectedly"
    eof = False
    discard = False
    code = None

    def receive(text: str) -> None:
        if monitor is not None:
            monitor.line(text, time.monotonic())
        line(text)

    lines = Lines(receive)
    with selectors.DefaultSelector() as selector:
        def read(wait: float) -> None:
            nonlocal eof
            if eof:
                if wait > 0:
                    time.sleep(wait)
                return
            if not selector.select(wait):
                return
            chunk = os.read(process.stdout.fileno(), 65536)
            if chunk:
                if not discard:
                    write(chunk)
                    lines.feed(chunk)
            else:
                selector.unregister(process.stdout)
                eof = True
                if not discard:
                    lines.feed(b"", final=True)

        def drain(deadline: float) -> None:
            while not eof and time.monotonic() < deadline:
                read(min(0.05, max(0.0, deadline - time.monotonic())))

        def stop(number: int, grace: float) -> bool:
            # Signal the group, not just the wrapper. Build.py handles SIGINT
            # and forwards it to its separately owned SCons process group.
            signalled = send(process, number)
            deadline = time.monotonic() + grace
            while time.monotonic() < deadline and (process.poll() is None or not eof):
                read(min(0.05, max(0.0, deadline - time.monotonic())))
            if process.poll() is None or not eof:
                send(process, signal.SIGTERM)
                deadline = time.monotonic() + 2
                while time.monotonic() < deadline and (process.poll() is None or not eof):
                    read(min(0.05, max(0.0, deadline - time.monotonic())))
            if process.poll() is None or not eof:
                send(process, signal.SIGKILL)
                drain(time.monotonic() + 2)
            process.wait(timeout=2)
            return signalled

        try:
            selector.register(process.stdout, selectors.EVENT_READ)
            while True:
                now = time.monotonic()
                progress(now - start, monitor)
                code = process.poll()
                if code is not None:
                    drain(now + 1)
                    if monitor is None:
                        status = Status.Passed if code == 0 and eof else Status.Failed
                        reason = ("command completed" if status == Status.Passed else
                                  f"command exited with status {code}" if code != 0 else "child output remained open")
                    else:
                        reason = monitor.error or f"QEMU exited unexpectedly with status {code}"
                    break

                if monitor is not None:
                    if monitor.error:
                        reason = monitor.error
                        break
                    if eof:
                        reason = "QEMU diagnostic stream closed before intentional shutdown"
                        break
                    if monitor.completed_at is not None:
                        if monitor.completed_at > start + timeout:
                            status, reason = Status.Timeout, "boot completion deadline exceeded"
                            break
                        deadline = monitor.completed_at + task.boot.observation
                        if now >= deadline:
                            # Recheck output already waiting before ending observation.
                            read(0)
                            code = process.poll()
                            if code is not None:
                                reason = f"QEMU exited unexpectedly with status {code}"
                            elif monitor.error or eof:
                                reason = monitor.error or "QEMU diagnostic stream closed"
                            else:
                                status, reason = Status.Passed, "all boot milestones and runtime observation satisfied"
                            break
                    else:
                        deadline = start + timeout
                        if now >= deadline:
                            status, reason = Status.Timeout, "boot completion deadline exceeded"
                            break
                else:
                    deadline = start + timeout
                    if now >= deadline:
                        status, reason = Status.Timeout, "command deadline exceeded"
                        break

                read(min(0.1, max(0.0, deadline - now)))
        except KeyboardInterrupt:
            status, reason = Status.Cancelled, "interrupted by user"
        except BaseException:
            discard = True
            raise
        finally:
            try:
                # A child that exited naturally may leave descendants holding
                # its pipe; they must not outlive the verification task.
                if monitor is not None and status == Status.Passed and process.poll() is not None:
                    status, reason = Status.Failed, f"QEMU exited unexpectedly with status {process.returncode}"
                if process.poll() is None or not eof:
                    signalled = stop(signal.SIGTERM if monitor is not None else signal.SIGINT,
                                     2 if monitor is not None else 12)
                    if monitor is not None and status == Status.Passed and not signalled:
                        status, reason = Status.Failed, "QEMU exited before intentional shutdown"
                if not eof and not discard:
                    lines.feed(b"", final=True)
            finally:
                if process.poll() is None:
                    send(process, signal.SIGKILL)
                    process.wait(timeout=2)
                process.stdout.close()

        if monitor is not None and status == Status.Passed and monitor.error:
            status, reason = Status.Failed, monitor.error
        if not eof and status == Status.Passed:
            status, reason = Status.Failed, "could not collect complete child output"

    return Outcome(status, time.monotonic() - start, reason, process.returncode,
                   tuple(marker for marker in monitor.required if marker in monitor.observed) if monitor else (),
                   monitor.missing if monitor else ())
