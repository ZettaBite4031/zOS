#!/usr/bin/env python3
"""Validate configured tool paths, firmware pairing, schema, and pinned versions."""
from __future__ import annotations

from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from Toolchain import Toolchain


def main() -> int:
    try:
        toolchain = Toolchain.Load(ROOT)
        report = toolchain.VersionReport()
        print(f"zOS development environment: {ROOT}")
        for name, value in report.items():
            print(f"  {name:<10} {value}")
        toolchain.ValidateVersions(report)
        debugger = toolchain.Bin / "gdb"
        if not debugger.is_file():
            raise RuntimeError("Configured GDB facade is missing; run ./Tools/SetupDevEnv.sh.")
        print("  GDB        " + subprocess.check_output([str(debugger), "--version"], text=True, timeout=15).splitlines()[0])
        print(f"  OVMF code  {toolchain.OvmfCode}")
        print(f"  OVMF vars  {toolchain.OvmfVariablesTemplate}")
        print(f"  QEMU accel {toolchain.QemuAccelerator}")
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"[zOS error] {error}", file=sys.stderr)
        return 1
    print("Environment verification passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
