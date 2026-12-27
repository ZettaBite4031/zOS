#!/usr/bin/env python3
"""Exercise the production boot package parser and firmware reader on the host."""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from BootPackage import PackBootModules, WriteBootPackageDigest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    configured = ROOT / ".zos" / "Toolchain" / "bin" / "clang++"
    default_compiler = os.environ.get("CXX") or (shlex.quote(str(configured)) if configured.is_file() else shutil.which("clang++") or shutil.which("g++"))
    parser.add_argument("--cxx", default=default_compiler)
    args = parser.parse_args()
    if not args.cxx:
        parser.error("a host C++23 compiler is required; use --cxx")

    modules = [("Hello.sys", bytes([1, 2, 3])), ("Other.sys", bytes([4, 5, 6, 7, 8]))]
    for invalid in ([("Hello.sys", b"x"), ("hello.sys", b"y")], [("../bad.sys", b"x")],
                    [("Empty.sys", b"")], [(f"{i}.sys", b"x") for i in range(65)]):
        try:
            PackBootModules(invalid)
        except ValueError:
            continue
        raise AssertionError("Invalid module selection accepted.")

    with tempfile.TemporaryDirectory(prefix="zos-boot-package-") as temporary:
        directory = Path(temporary)
        full, empty = directory / "full.zbp", directory / "empty.zbp"
        full.write_bytes(PackBootModules(modules))
        empty.write_bytes(PackBootModules([]))
        assert full.read_bytes() == PackBootModules(modules)
        digest_source = directory / "BootPackageDigest.cpp"
        WriteBootPackageDigest([digest_source], [full], {})
        vectors = []
        for length in (0, 1, 3, 55, 56, 57, 63, 64, 65, 119, 120, 127, 128, 4096, 65537):
            data = bytes((i * 37 + 19) & 255 for i in range(length))
            path = directory / f"sha-{length}.bin"
            path.write_bytes(data)
            vectors.extend([str(path), hashlib.sha256(data).hexdigest()])

        for optimization in ("-O0", "-O2"):
            executable = directory / f"boot-package{optimization}"
            command = [*shlex.split(args.cxx), "-std=c++23", optimization, "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                       "-fsanitize=undefined,bounds", "-fno-sanitize-recover=all", "-I", str(ROOT),
                       str(ROOT / "Tools/Tests/BootPackage.cpp"), str(digest_source), "-o", str(executable)]
            subprocess.run(command, check=True)
            print(f"{optimization}:", flush=True)
            subprocess.run([str(executable), str(full), str(empty), *vectors], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
