#!/usr/bin/env python3
"""Test the production driver matching and dependency planner on the host."""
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
    with tempfile.TemporaryDirectory(prefix="zos-driver-selection-") as temporary:
        for optimization in ("-O0", "-O2"):
            executable = Path(temporary) / f"drivers{optimization}"
            command = [*shlex.split(args.cxx), "-std=c++23", optimization, "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                       "-fsanitize=undefined,bounds", "-fno-sanitize-recover=all", "-I", str(ROOT)]
            subprocess.run([*command, str(ROOT / "Tools/Tests/DriverSelection.cpp"), "-o", str(executable)], check=True)
            print(f"{optimization}:", flush=True)
            subprocess.run([str(executable)], check=True)
            interfaces = Path(temporary) / f"interfaces{optimization}"
            subprocess.run([*command, str(ROOT / "Tools/Tests/InterfaceContracts.cpp"), "-o", str(interfaces)], check=True)
            subprocess.run([str(interfaces)], check=True)
            lifecycle = Path(temporary) / f"lifecycle{optimization}"
            subprocess.run([*command, str(ROOT / "Tools/Tests/DriverLifecycle.cpp"), "-o", str(lifecycle)], check=True)
            subprocess.run([str(lifecycle)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
