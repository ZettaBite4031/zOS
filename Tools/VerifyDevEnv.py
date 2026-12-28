#!/usr/bin/env python3
"""Validate configured tool paths, firmware pairing, schema, and pinned versions."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from Toolchain import Toolchain


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report-only", action="store_true", help="report actual versions without checking pins")
    parser.add_argument("--report-json", type=Path, help="also record the version report")
    args = parser.parse_args()
    try:
        toolchain = Toolchain.Load(ROOT)
        report = toolchain.VersionReport()
        print(f"zOS development environment: {ROOT}")
        for name, value in report.items():
            print(f"  {name:<10} {value}")
        debugger = toolchain.Bin / "gdb"
        report["GDB"] = subprocess.check_output([str(debugger), "--version"], text=True, timeout=15).splitlines()[0] if debugger.is_file() else "missing"
        report["OVMF code"] = str(toolchain.OvmfCode)
        report["OVMF vars"] = str(toolchain.OvmfVariablesTemplate)
        report["QEMU accel"] = toolchain.QemuAccelerator
        for name in ("GDB", "OVMF code", "OVMF vars", "QEMU accel"):
            print(f"  {name:<10} {report[name]}")
        if args.report_json:
            args.report_json.parent.mkdir(parents=True, exist_ok=True)
            args.report_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        if not args.report_only:
            toolchain.ValidateVersions(report)
            if not debugger.is_file():
                raise RuntimeError("Configured GDB facade is missing; run ./Tools/SetupDevEnv.sh.")
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"[zOS error] {error}", file=sys.stderr)
        return 1
    print("Environment versions recorded without pin validation." if args.report_only else "Environment verification passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
