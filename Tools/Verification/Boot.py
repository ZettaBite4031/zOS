"""Profile-specific boot evidence and QEMU command preparation."""
from __future__ import annotations

import shutil
import sys
from pathlib import Path

from .Model import Boot

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from Execution import CreateQemuCommand
from Toolchain import Toolchain


REQUIRED = (
    "[zOS/Runtime] Native zOS user runtime verified.",
    "[zOS/City] First City verified.",
    "[zOS/Object] Kernel object and handle model verified.",
    "[zOS/Sync] Waitable synchronization model verified.",
    "[zOS/Sync] Native wait cancellation and closure verified.",
    "[zOS/Service] Failed peer released blocked client and IPC endpoints.",
    "[zOS/Service] Cooperative shutdown and terminal reclamation verified.",
    "[zOS/Section] Shared sections and mapped memory verified.",
    "[zOS/Section] Final view and handle release reclaimed backing.",
    "[zOS/IPC] Native IPC model verified.",
    "[zOS/Service] Native system service model verified.",
    "[zOS/Security] Process security foundation verified.",
    "[zOS/Handle] Exhausted generations retire safely.",
    "[zOS/Memory] BSP allocator preemption stress verified.",
    "[zOS/Mutex] Exiting owner wakes waiters as abandoned.",
    "[zOS/Mutex] Faulting owner wakes waiters as abandoned.",
    "[zOS/Process] Repeated native process and ZDL reclamation verified.",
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
    "[zOS/IV-H] Driver lifecycle and persistent device ownership verified.",
    "[zOS/IOMMU] VT-d translation active; two isolated EDU requesters.",
    "[zOS/Object] Owner release, closing, and final destruction verified.",
    "[zOS/Object] Mutex ownership and armed timer references drained.",
    "[zOS/Sync] Timer cancellation and close drained blocked operations.",
    "[zOS/Section] Final release returned physical pages and heap metadata.",
    "[zOS/Scheduler] Dedicated idle context initialized.",
    "[zOS/Scheduler] Final runnable exit, idle dispatch, and timer wake verified.",
    "[zOS/Process] Prepared launch rollback and reclamation verified.",
    "[zOS/Runtime] Bootstrap execution resources reclaimed.",
    "[zOS/Runtime] Bootstrap retired; IRQ-submitted supervision slept and woke repeatedly.",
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
    "[zOS/Object] Owner release, closing, and final destruction verified.",
    "[zOS/Object] Mutex ownership and armed timer references drained.",
    "[zOS/Sync] Timer cancellation and close drained blocked operations.",
    "[zOS/Section] Final release returned physical pages and heap metadata.",
    "[zOS/Scheduler] Dedicated idle context initialized.",
    "[zOS/Scheduler] Final runnable exit, idle dispatch, and timer wake verified.",
    "[zOS/Process] Prepared launch rollback and reclamation verified.",
    "[zOS/Runtime] Bootstrap execution resources reclaimed.",
    "[zOS/Runtime] Bootstrap retired; IRQ-submitted supervision slept and woke repeatedly.",
    "[zOS/Kernel] Permanent kernel runtime entered.",
)


COMPLETION = "[zOS/Kernel] Permanent kernel runtime entered."
TRANSLATED = "[zOS/IOMMU] VT-d translation active; two isolated EDU requesters."
UNTRANSLATED = "[zOS/IOMMU] DMAR absent; untranslated fixture DMA only."
STEP31C = "[zOS/Step31C] Translated DMA, cross-domain denial, and revocation verified."
CORE_ONLY = "[zOS/Tests] Core profile: integration suite omitted."
PCI_PREFIX = "[zOS/PCI] Discovery complete. Devices: "


def required_markers(profile: str, iommu: bool) -> tuple[str, ...]:
    if profile == "Core":
        return CORE_REQUIRED
    if not iommu:
        return tuple(marker for marker in REQUIRED if marker not in {TRANSLATED, STEP31C}) + (UNTRANSLATED,)
    return REQUIRED


class BootMonitor:
    def __init__(self, boot: Boot) -> None:
        self.boot = boot
        self.required = required_markers(boot.profile, boot.iommu)
        self.observed: set[str] = set()
        self.forbidden = {TRANSLATED, STEP31C} if not boot.iommu or boot.profile == "Core" else {UNTRANSLATED}
        if boot.profile == "Core":
            self.forbidden.add("[zOS/Section] Final view and handle release reclaimed backing.")
            self.forbidden.update((
                "[zOS/Process] Repeated native process and ZDL reclamation verified.",
                "[zOS/Sync] Native wait cancellation and closure verified.",
                "[zOS/Service] Failed peer released blocked client and IPC endpoints.",
                "[zOS/Service] Cooperative shutdown and terminal reclamation verified.",
            ))
            self.forbidden.update(marker for marker in REQUIRED if marker.startswith(("[zOS/Step30]", "[zOS/Step31", "[zOS/Step32]", "[zOS/IV-H]")))
        else:
            self.forbidden.update((CORE_ONLY, "[zOS/Drivers] Core profile: no boot drivers selected.",
                                   "[zOS/Devices] Core profile: no device interfaces published."))
        self.last = ""
        self.completed_at: float | None = None
        self.error = ""

    @property
    def missing(self) -> tuple[str, ...]:
        return tuple(marker for marker in self.required if marker not in self.observed)

    def line(self, line: str, now: float) -> None:
        # Intentional user faults and service failure probes are not kernel fatals.
        if "FATAL:" in line:
            self.error = self.error or line
        if line in self.forbidden:
            self.error = self.error or f"unexpected profile milestone: {line}"
        for marker in self.required:
            if line == marker or (marker == PCI_PREFIX and line.startswith(marker) and line[len(marker):].isdigit()):
                self.observed.add(marker)
                self.last = marker
        if line == COMPLETION:
            if self.missing:
                self.error = self.error or "runtime entered with missing milestones"
            elif self.completed_at is not None:
                self.error = self.error or "kernel runtime entered more than once"
            else:
                self.completed_at = now


def boot_command(boot: Boot, root: Path, directory: Path) -> tuple[str, ...]:
    toolchain = Toolchain.Load(root)
    directory.mkdir(parents=True, exist_ok=True)
    # Each attempt owns its firmware variables and writable FAT directory.
    staged = root / "Output" / boot.configuration / "AMD64"
    if boot.profile == "Core":
        staged /= "Core"
    esp = directory / "ESP"
    variables = directory / "OVMF_VARS.fd"
    shutil.copytree(staged / "ESP", esp)
    shutil.copy2(toolchain.OvmfVariablesTemplate, variables)
    command = CreateQemuCommand(root, toolchain, boot.configuration, "AMD64", tests=boot.profile,
                                iommu=boot.iommu, variables_path=variables, esp_directory=esp)
    command[command.index("-display") + 1] = "none"
    return tuple(command)
