#!/usr/bin/env python3
"""Validate ELF admission, platform discovery, and mock UEFI handoff ownership."""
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
    with tempfile.TemporaryDirectory(prefix="zos-executable-admission-") as temporary:
        for optimization in ("-O0", "-O2"):
            executable = Path(temporary) / "executable-admission"
            subprocess.run([*shlex.split(args.cxx), "-std=c++23", optimization,
                            "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                            "-fsanitize=undefined", "-fno-sanitize-recover=all",
                            "-I", str(ROOT), str(ROOT / "Tools/Tests/ExecutableAdmission.cpp"),
                            "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)
            subprocess.run([str(executable), "handoff"], check=True)
            print(f"{optimization}: ELF admission and UEFI handoff ownership verified.", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
