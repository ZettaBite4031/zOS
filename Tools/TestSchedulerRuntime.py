#!/usr/bin/env python3
"""Run production scheduler/wait/deferred logic with host context transfers."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    configured = ROOT / ".zos" / "Toolchain" / "bin" / "clang++"
    default_compiler = os.environ.get("CXX") or (shlex.quote(str(configured)) if configured.is_file() else shutil.which("clang++") or shutil.which("g++"))
    parser.add_argument("--cxx", default=default_compiler)
    args = parser.parse_args()
    if not args.cxx:
        parser.error("a host C++23 compiler is required; use --cxx")
    with tempfile.TemporaryDirectory(prefix="zos-scheduler-") as temp:
        for optimization in ("-O0", "-O2"):
            executable = Path(temp) / "scheduler"
            subprocess.run([*shlex.split(args.cxx), "-std=c++23", optimization,
                "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-fsanitize=undefined",
                "-fno-sanitize-recover=all", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-I", str(ROOT / "Tools/Tests/Fakes"), "-I", str(ROOT),
                str(ROOT / "Tools/Tests/SchedulerRuntime.cpp"),
                str(ROOT / "Kernel/Scheduling/Scheduler.cpp"),
                str(ROOT / "Kernel/Synchronization/WaitQueue.cpp"),
                str(ROOT / "Kernel/Runtime/DeferredWork.cpp"),
                *[str(ROOT / path) for path in (
                    "Kernel/Objects/Object.cpp", "Kernel/Objects/ObjectRights.cpp", "Kernel/Security/Policy.cpp",
                    "Kernel/Synchronization/Event.cpp", "Kernel/Synchronization/Semaphore.cpp",
                    "Kernel/Synchronization/Mutex.cpp", "Kernel/Synchronization/Timer.cpp", "Kernel/IPC/Port.cpp",
                )], "-o", str(executable)], check=True)
            print(f"{optimization}:", flush=True)
            subprocess.run([str(executable)], check=True, timeout=10)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
