#!/usr/bin/env python3
"""Test PCI resources, DMA, EDU, and remapping table formats on the host."""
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
    with tempfile.TemporaryDirectory(prefix="zos-pci-resources-") as temporary:
        for optimization in ("-O0", "-O2"):
            executable = Path(temporary) / f"drivers{optimization}"
            command = [*shlex.split(args.cxx), "-std=c++23", optimization, "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                       "-fsanitize=undefined,bounds", "-fno-sanitize-recover=all", "-I", str(ROOT)]
            subprocess.run([*command, str(ROOT / "Tools/Tests/PciResources.cpp"), "-o", str(executable)], check=True)
            print(f"{optimization}:", flush=True)
            subprocess.run([str(executable)], check=True)
            dma = Path(temporary) / f"dma{optimization}"
            subprocess.run([*command, str(ROOT / "Tools/Tests/DmaTransfers.cpp"), str(ROOT / "Drivers/Tests/Edu/Edu.cpp"),
                            "-o", str(dma)], check=True)
            subprocess.run([str(dma)], check=True)
            persistent = Path(temporary) / f"persistent{optimization}"
            subprocess.run([*command, str(ROOT / "Tools/Tests/PersistentDevice.cpp"), str(ROOT / "Drivers/Tests/PciTest/PciTest.cpp"),
                            "-o", str(persistent)], check=True)
            subprocess.run([str(persistent)], check=True)
            iommu = Path(temporary) / f"iommu{optimization}"
            subprocess.run([*command, str(ROOT / "Tools/Tests/IommuTables.cpp"), "-o", str(iommu)], check=True)
            subprocess.run([str(iommu)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
