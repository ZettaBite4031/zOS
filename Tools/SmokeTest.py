#!/usr/bin/env python3
"""Run a bounded headless boot; a healthy guest remains running until the deadline."""
from __future__ import annotations

import argparse
import math
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from Execution import CreateQemuCommand
from Toolchain import Toolchain

REQUIRED = (
    "[zOS/Runtime] Native zOS user runtime verified.",
    "[zOS/City] First City verified.",
    "[zOS/Object] Kernel object and handle model verified.",
    "[zOS/Sync] Waitable synchronization model verified.",
    "[zOS/Section] Shared sections and mapped memory verified.",
    "[zOS/IPC] Native IPC model verified.",
    "[zOS/Service] Native system service model verified.",
    "[zOS/Security] Process security foundation verified.",
    "[zOS/Handle] Exhausted generations retire safely.",
    "[zOS/Memory] BSP allocator preemption stress verified.",
    "[zOS/Mutex] Exiting owner wakes waiters as abandoned.",
    "[zOS/Mutex] Faulting owner wakes waiters as abandoned.",
    "[zOS/ZDL] Native ZDL imports, initialization, permissions, and rollback verified.",
    "[zOS/Step27] Native module loader verified.",
    "[zOS/Step28] Native driver entry, relocation, permissions, and rollback verified.",
    "[zOS/Boot] Boot module package authenticated and loaded.",
    "[zOS/Step29] Native boot module package verified.",
    "[zOS/Step30] PCI discovery, dependency ordering, and native device binding verified.",
    "[zOS/Step31A] PCI resources, device MMIO, and resource release verified.",
    "[zOS/Step31B] DMA allocation, bidirectional transfer, and release verified.",
    "[zOS/Step31C] Translated DMA, cross-domain denial, and revocation verified.",
    "[zOS/Step32] Device interface publication, versioning, and dispatch verified.",
    "[zOS/IOMMU] VT-d translation active; two isolated EDU requesters.",
    "[zOS/Kernel] Permanent kernel runtime entered.",
)
CORE_REQUIRED = (
    "[zOS/Boot] Boot module package authenticated and loaded.",
    "[zOS/Step29] Native boot module package verified.",
    "[zOS/PCI] Discovery complete. Devices: ",
    "[zOS/Drivers] Core profile: no boot drivers selected.",
    "[zOS/Devices] Core profile: no device interfaces published.",
    "[zOS/Service] Service readiness handshake verified.",
    "[zOS/Tests] Core profile: integration suite omitted.",
    "[zOS/IOMMU] DMAR absent; untranslated fixture DMA only.",
    "[zOS/Kernel] Permanent kernel runtime entered.",
)


def EvaluateBoot(output: str, return_code: int | None, tests: str = "Full", iommu: bool = True) -> tuple[str, ...]:
    errors = []
    if return_code is not None:
        errors.append(f"QEMU exited unexpectedly with status {return_code}")
    if "FATAL:" in output:
        errors.append("kernel fatal diagnostic")
    required = REQUIRED if tests == "Full" else CORE_REQUIRED
    if tests == "Full" and not iommu:
        required = tuple(marker for marker in required if not marker.startswith(("[zOS/Step31C]", "[zOS/IOMMU] VT-d translation active"))) + (
            "[zOS/IOMMU] DMAR absent; untranslated fixture DMA only.",
        )
        if "[zOS/Step31C]" in output:
            errors.append("unexpected translated DMA milestone")
    if (tests == "Core" or not iommu) and "[zOS/IOMMU] VT-d translation active" in output:
        errors.append("unexpected VT-d activation")
    missing = [marker for marker in required if marker not in output]
    if missing:
        errors.append("missing milestones: " + ", ".join(missing))
    return tuple(errors)


def _stop(process):
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        return process.communicate(timeout=2)[0]
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        return process.communicate()[0]


def RunBoot(command: list[str], directory: Path, timeout: float) -> tuple[str, int | None]:
    process = subprocess.Popen(command, cwd=directory, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    try:
        output = process.communicate(timeout=timeout)[0]
        return output.decode(errors="replace"), process.returncode
    except subprocess.TimeoutExpired:
        return _stop(process).decode(errors="replace"), None
    except BaseException:
        _stop(process)
        raise


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--configuration", choices=("Debug", "Release"), default="Debug")
    parser.add_argument("--tests", choices=("Full", "Core"), default="Full")
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--log", type=Path, help="complete boot log; defaults to the selected output profile")
    parser.add_argument("--skip-build", action="store_true", help="use an already-built matching configuration/profile")
    parser.add_argument("--without-iommu", action="store_true", help="exercise untranslated Full DMA")   
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("timeout must be finite and positive")
    if not args.skip_build:
        subprocess.run([sys.executable, str(ROOT / "Build.py"), "build", f"Configuration={args.configuration}", f"Tests={args.tests}"], cwd=ROOT, check=True)
    toolchain = Toolchain.Load(ROOT)
    staged = ROOT / "Output" / args.configuration / "AMD64"
    if args.tests == "Core":
        staged /= "Core"
    variables = staged / "Firmware" / "OVMF_VARS.fd"
    if not variables.exists():
        variables.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(toolchain.OvmfVariablesTemplate, variables)
    command = CreateQemuCommand(ROOT, toolchain, args.configuration, "AMD64", tests=args.tests, iommu=not args.without_iommu)
    command[command.index("-display") + 1] = "none"
    print(f"Running {args.configuration}/{args.tests} headless smoke test ({'untranslated' if args.without_iommu or args.tests == 'Core' else 'VT-d'})...", flush=True)
    output, return_code = RunBoot(command, ROOT, args.timeout)
    log = args.log or staged / "Smoke" / ("Boot-Untranslated.log" if args.without_iommu else "Boot.log")
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text(output, encoding="utf-8")
    print(output[-16000:], end="" if output.endswith("\n") else "\n")
    errors = EvaluateBoot(output, return_code, args.tests, not args.without_iommu)
    for error in errors:
        print(f"FAIL: {error}", file=sys.stderr)
    print(f"Complete boot log: {log}")
    if errors:
        return 1
    print(f"PASS: {args.configuration}/{args.tests} milestones reached; guest remained running through the deadline")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
