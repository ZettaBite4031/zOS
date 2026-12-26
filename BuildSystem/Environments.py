"""Construction environments for boot, kernel, and native user images."""
from __future__ import annotations

import os
from pathlib import Path
from SCons.Script import Environment
from Toolchain import Toolchain

ELF_FLAGS = ("-fno-pic", "-fno-pie", "-ffunction-sections", "-fdata-sections")
ELF_LINK_FLAGS = ("-nostdlib", "-static", "--gc-sections", "-z", "max-page-size=0x1000")


def _environment(repo_root: Path, toolchain: Toolchain, config: str, target: str, suffix: str):
    host = os.environ.copy()
    host["PATH"] = f"{toolchain.Bin}{os.pathsep}{host.get('PATH', '')}"
    environment = Environment(tools=["clang", "clangxx"], ENV=host,
                              CC=str(toolchain.Clang), CXX=str(toolchain.ClangXX),
                              OBJSUFFIX=suffix, CPPPATH=[str(repo_root)])
    environment.Append(
        CCFLAGS=[f"--target={target}", "-ffreestanding", "-fno-stack-protector",
                 "-Wall", "-Wextra", "-Wpedantic", "-Werror"],
        CFLAGS=["-std=c17"],
        CXXFLAGS=["-std=c++23", "-fno-exceptions", "-fno-rtti",
                  "-fno-threadsafe-statics", "-fno-use-cxa-atexit"],
    )
    environment.Append(CCFLAGS=["-O0", "-g", "-fno-omit-frame-pointer"] if config == "Debug" else ["-O2", "-g"])
    return environment


def CreateUefiEnvironment(repo_root: Path, toolchain: Toolchain, config: str):
    environment = _environment(repo_root, toolchain, config, "x86_64-pc-win32-coff", ".obj")
    environment["LINK"] = str(toolchain.LldLink)
    environment.Append(CCFLAGS=["-fshort-wchar"])
    environment["UEFI_LINKFLAGS"] = ["/nologo", "/subsystem:efi_application", "/entry:EfiMain", "/nodefaultlib", "/fixed:no"]
    return environment


def CreateKernelEnvironment(repo_root: Path, toolchain: Toolchain, config: str):
    environment = _environment(repo_root, toolchain, config, "x86_64-unknown-none-elf", ".o")
    environment["LINK"] = str(toolchain.Lld)
    environment.Append(CCFLAGS=[*ELF_FLAGS, "-mno-red-zone", "-mno-mmx", "-mno-sse", "-mno-sse2"])
    environment["KERNEL_LINKFLAGS"] = list(ELF_LINK_FLAGS)
    return environment


def CreateUserEnvironment(repo_root: Path, toolchain: Toolchain, config: str):
    environment = _environment(repo_root, toolchain, config, "x86_64-unknown-none-elf", ".o")
    environment["LINK"] = str(toolchain.Lld)
    environment.Append(CCFLAGS=[*ELF_FLAGS, "-fno-builtin", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables"])
    environment["USER_LINKFLAGS"] = list(ELF_LINK_FLAGS)
    environment["DYNAMIC_USER_LINKFLAGS"] = ["-nostdlib", "--gc-sections", "--hash-style=sysv", "--no-as-needed", "-z", "now", "-z", "max-page-size=0x1000"]
    environment["ZDL_LINKFLAGS"] = ["-nostdlib", "-shared", "--gc-sections", "--hash-style=sysv", "-z", "now", "-z", "max-page-size=0x1000"]
    return environment
