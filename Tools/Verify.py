#!/usr/bin/env python3
"""zOS verification — boot deadlines, repeatable plans and durable diagnostics."""
from __future__ import annotations

import argparse
import ast
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from Terminal import clean
from Verification.Boot import boot_command
from Verification.Console import Console
from Verification.Model import Outcome, Status
from Verification.Plans import CONFIGURATIONS, MODES, PROFILES, make_plan
from Verification.Reports import Reports
from Verification.Runner import run_process

ROOT = Path(__file__).resolve().parents[1]


def parser() -> argparse.ArgumentParser:
    result = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""examples:
  python3 Tools/Verify.py --host-only
  python3 Tools/Verify.py --mode Acceptance --tests Full Core
  python3 Tools/Verify.py --mode Stress --configuration Debug --tests Full --iterations 20
  python3 Tools/Verify.py --mode Soak --duration 600
  python3 Tools/Verify.py --mode All --jobs 2

All timings are in seconds. Timeout is the boot deadline, not the soak duration.""")
    result.add_argument("--mode", choices=MODES, default="Acceptance")
    result.add_argument("--host-only", action="store_true")
    result.add_argument("--configuration", choices=CONFIGURATIONS, nargs="+")
    result.add_argument("--tests", choices=PROFILES, nargs="+")
    result.add_argument("--timeout", type=float, default=30.0, help="deadline to reach every boot milestone")
    result.add_argument("--settle", type=float, default=2.0, help="runtime observation after boot (not part of the boot deadline)")
    result.add_argument("--task-timeout", type=float, default=900.0, help="deadline for each host check or build")
    result.add_argument("--iterations", type=int, default=20, help="repeated boots per stress scenario")
    result.add_argument("--duration", type=float, default=600.0, help="runtime observation per soak scenario")
    result.add_argument("--jobs", type=int, default=4)
    result.add_argument("--cxx", help="host C++23 compiler command")
    result.add_argument("--skip-environment-check", action="store_true", help="report versions without checking pins")
    result.add_argument("--iommu", choices=("auto", "translated", "untranslated"), default="auto")
    result.add_argument("--skip-build", action="store_true", help="Smoke only: reuse an already-built matching image")
    result.add_argument("--keep-going", action=argparse.BooleanOptionalAction, default=None, help="continue independent tasks after a failure (default on for All)")
    result.add_argument("--verbose", action="store_true")
    result.add_argument("--plain", action="store_true", help="no dynamic cursor rendering or color")
    result.add_argument("--color", choices=("auto", "always", "never"), default="auto")
    result.add_argument("--no-color", dest="color", action="store_const", const="never")
    result.add_argument("--ascii", action="store_true")
    result.add_argument("--log-dir", type=Path, default=ROOT / "Output/Verification")
    result.add_argument("--log", type=Path, help="also stream the single Smoke boot to this explicit path")
    result.add_argument("--syntax-only", action="store_true", help=argparse.SUPPRESS)
    return result


def syntax_check() -> int:
    for directory, children, files in os.walk(ROOT):
        children[:] = [name for name in children if name not in {".git", ".zos", "Output", "__pycache__"}]
        for name in files:
            path = Path(directory) / name
            if path.suffix == ".py" or path.name in {"SConstruct", "SConscript"}:
                ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
    subprocess.run(["bash", "-n", str(ROOT / "Tools/SetupDevEnv.sh")], cwd=ROOT, check=True)
    print("Python, SCons and shell syntax verified.")
    return 0


def main(arguments: list[str] | None = None) -> int:
    cli = parser()
    args = cli.parse_args(arguments)
    if args.syntax_only:
        try:
            return syntax_check()
        except (OSError, SyntaxError, subprocess.SubprocessError) as error:
            print(f"FAIL: {error}", file=sys.stderr)
            return 1

    full_matrix = args.mode in ("Acceptance", "All")
    args.configuration = list(dict.fromkeys(args.configuration or (["Debug", "Release"] if full_matrix else ["Debug"])))
    # Acceptance retains the historical default Full profile; All covers both.
    args.tests = list(dict.fromkeys(args.tests or (["Full", "Core"] if args.mode == "All" else ["Full"])))
    args.keep_going = args.mode == "All" if args.keep_going is None else args.keep_going
    if args.jobs < 1 or not 1 <= args.iterations <= 1000:
        cli.error("jobs must be positive and iterations must be between 1 and 1000")
    if any(not math.isfinite(value) or value <= 0 for value in (args.timeout, args.task_timeout, args.duration)):
        cli.error("boot timeout, task timeout and soak duration must be finite and positive")
    if not math.isfinite(args.settle) or args.settle < 0:
        cli.error("settle must be finite and nonnegative")
    if args.skip_build and args.mode != "Smoke":
        cli.error("--skip-build is limited to Smoke mode")
    if args.iommu == "translated" and "Core" in args.tests and not args.host_only:
        cli.error("Core does not provide VT-d; select Full or use --iommu auto")
    tasks = make_plan(ROOT, args)
    if args.log and (args.mode != "Smoke" or sum(task.boot is not None for task in tasks) != 1):
        cli.error("--log requires exactly one Smoke boot")

    reports = None
    console = None
    started = time.monotonic()
    cancelled = False
    try:
        reports = Reports(ROOT, args.log_dir.resolve(), args, tasks)
        console = Console(args, len(tasks))
        console.header(args, reports.path)
        if args.skip_environment_check:
            console.line("  Version pins not checked; this is not pinned-toolchain acceptance.", "warning")
        stopped = False
        outcomes = {}
        for task in tasks:
            blocked = [required for required in task.requires if outcomes[required].status != Status.Passed]
            console.begin(task, pending=not (stopped or blocked))
            if stopped or blocked:
                outcome = Outcome(Status.Skipped, 0, "prior failure" if stopped else "prerequisite failed: " + ", ".join(blocked))
            else:
                reports.begin(task)
                task_start = time.monotonic()
                try:
                    with reports.capture(task, args.log if task.boot else None) as write:
                        command = task.command
                        if task.key == "Environment":
                            command += ("--report-json", str(reports.path / "Host/Environment.json"))
                        if task.boot:
                            with tempfile.TemporaryDirectory(prefix="Guest-", dir=reports.path) as directory:
                                command = boot_command(task.boot, ROOT, Path(directory))
                                reports.command(task, command)
                                outcome = run_process(task, command, ROOT, args.timeout, write, console.output, console.progress)
                        else:
                            reports.command(task, command)
                            outcome = run_process(task, command, ROOT, args.task_timeout, write, console.output, console.progress)
                except KeyboardInterrupt:
                    outcome = Outcome(Status.Cancelled, time.monotonic() - task_start, "interrupted by user")
                except (OSError, RuntimeError, subprocess.SubprocessError, ValueError) as error:
                    outcome = Outcome(Status.Failed, time.monotonic() - task_start, str(error))
                    log = reports.path / task.log
                    log.parent.mkdir(parents=True, exist_ok=True)
                    with log.open("a", encoding="utf-8") as stream:
                        stream.write(f"\nFAIL: {error}\n")
                if outcome.status == Status.Cancelled:
                    cancelled = stopped = True
                elif outcome.status != Status.Passed and not args.keep_going:
                    stopped = True
            outcomes[task.key] = outcome
            reports.record(task, outcome)
            console.end(task, outcome, str(reports.path / task.log))

        reports.snapshot(finished=True)
        console.summary(list(outcomes.values()), time.monotonic() - started, reports.path)
        return 130 if cancelled else 0 if all(result.status == Status.Passed for result in outcomes.values()) else 1
    except KeyboardInterrupt:
        if reports is not None:
            for task in tasks:
                if task.key not in reports.results:
                    reports.record(task, Outcome(Status.Cancelled if task.key == reports.active else Status.Skipped, 0, "interrupted by user"))
            reports.snapshot(finished=True, cancelled=True)
        print("Verification interrupted.", file=sys.stderr)
        return 130
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"Verification failed: {clean(error)}", file=sys.stderr)
        return 1
    finally:
        if console is not None:
            console.clear()


if __name__ == "__main__":
    raise SystemExit(main())
