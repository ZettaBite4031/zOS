"""Structural and version validation of the repository-local toolchain."""
from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path
import re
import subprocess

LLVM_VERSION = "22.1.8"
SCONS_VERSION = "4.10.1"
MANIFEST_SCHEMA = 1


@dataclass(frozen=True)
class Toolchain:
    Root: Path
    Bin: Path
    Clang: Path
    ClangXX: Path
    Lld: Path
    LldLink: Path
    LlvmNm: Path
    LlvmReadObj: Path
    Qemu: Path
    OvmfCode: Path
    OvmfVariablesTemplate: Path
    QemuAccelerator: str

    @classmethod
    def Load(cls, repository_root: Path) -> "Toolchain":
        root = repository_root / ".zos" / "Toolchain"
        manifest_path = root / "Manifest.json"
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            if not isinstance(manifest, dict) or manifest.get("schema") != MANIFEST_SCHEMA:
                raise ValueError(f"toolchain manifest schema must be {MANIFEST_SCHEMA}")
            values = manifest["toolchain"]
            qemu, ovmf = values["qemu"], values["ovmf"]
            if not isinstance(qemu, dict) or not isinstance(ovmf, dict):
                raise ValueError("QEMU and OVMF manifest entries must be objects")
            accelerator = qemu.get("accelerator") or "tcg,thread=multi"
            if accelerator not in {"kvm", "tcg", "tcg,thread=single", "tcg,thread=multi"}:
                raise ValueError("unsupported QEMU accelerator")
            binary = root / "bin"
            toolchain = cls(root, binary, *(binary / name for name in ("clang", "clang++", "ld.lld", "lld-link", "llvm-nm", "llvm-readobj", "qemu-system-x86_64")),
                            Path(ovmf["code"]), Path(ovmf["variablesTemplate"]), accelerator)
            toolchain.Validate()
            return toolchain
        except (OSError, ValueError, KeyError, TypeError) as error:
            raise RuntimeError(f"Invalid zOS toolchain: {error}. Run ./Tools/SetupDevEnv.sh.") from error

    def Validate(self) -> None:
        required = (self.Clang, self.ClangXX, self.Lld, self.LldLink, self.LlvmNm, self.LlvmReadObj,
                    self.Qemu, self.OvmfCode, self.OvmfVariablesTemplate)
        missing = [str(path) for path in required if not path.is_file()]
        if missing:
            raise RuntimeError("Required toolchain files are missing:\n  " + "\n  ".join(missing))
        total = self.OvmfCode.stat().st_size + self.OvmfVariablesTemplate.stat().st_size
        if total not in {2 * 1024 * 1024, 4 * 1024 * 1024} or self.OvmfCode.stat().st_size <= self.OvmfVariablesTemplate.stat().st_size or any(path.stat().st_size % 4096 for path in (self.OvmfCode, self.OvmfVariablesTemplate)):
            raise RuntimeError("OVMF code and variables must form a matching supported 2 MiB or 4 MiB firmware pair.")

    def VersionReport(self) -> dict[str, str]:
        commands = {
            "Clang": [self.Clang, "--version"], "Clang++": [self.ClangXX, "--version"],
            "LLD": [self.Lld, "--version"], "lld-link": [self.LldLink, "--version"],
            "SCons": [self.Root / "Python" / "bin" / "python", "-c", "import SCons; print(SCons.__version__)"],
            "Python": [self.Root / "Python" / "bin" / "python", "--version"],
            "QEMU": [self.Qemu, "--version"],
        }
        result = {}
        for name, command in commands.items():
            lines = subprocess.check_output([str(word) for word in command], text=True, stderr=subprocess.STDOUT, timeout=15).splitlines()
            if not lines:
                raise RuntimeError(f"{name} reported no version.")
            result[name] = lines[0]
        return result

    @staticmethod
    def ValidateVersions(report: dict[str, str]) -> None:
        for name in ("Clang", "Clang++", "LLD", "lld-link"):
            if re.search(r"(?<![\d.])" + re.escape(LLVM_VERSION) + r"(?![\d.])", report.get(name, "")) is None:
                raise RuntimeError(f"{name} must report LLVM {LLVM_VERSION}; observed: {report.get(name, 'missing')}")
        if report.get("SCons") != SCONS_VERSION:
            raise RuntimeError(f"SCons must be {SCONS_VERSION}; observed: {report.get('SCons', 'missing')}")
        match = re.search(r"Python (\d+)\.(\d+)", report.get("Python", ""))
        if match is None or tuple(map(int, match.groups())) < (3, 10):
            raise RuntimeError("The toolchain Python must be 3.10 or newer.")
