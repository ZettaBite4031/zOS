#!/usr/bin/env python3
"""Run the production access-check code on the host; QEMU tests remain separate."""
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
    parser.add_argument("--sanitize", action="store_true", help="enable undefined-behavior and bounds checks")
    args = parser.parse_args()
    if not args.cxx:
        parser.error("a host C++23 compiler is required; use --cxx")
    compiler = shlex.split(args.cxx)
    with tempfile.TemporaryDirectory(prefix="zos-security-") as temporary:
        for optimization in ("-O0", "-O2"):
            executable = Path(temporary) / f"policy{optimization}"
            command = [*compiler, "-std=c++23", optimization, "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-I", str(ROOT)]
            if args.sanitize:
                command += ["-fsanitize=undefined,bounds", "-fno-sanitize-recover=all"]
            command += [str(ROOT / "Tools/Tests/SecurityPolicy.cpp"), str(ROOT / "Kernel/Security/Policy.cpp"), "-o", str(executable)]
            subprocess.run(command, check=True)
            print(f"{optimization}:", flush=True)
            subprocess.run([str(executable)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
