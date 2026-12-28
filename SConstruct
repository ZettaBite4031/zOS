from __future__ import annotations

import os
import shutil
import signal
import subprocess
import sys
from pathlib import Path
from SCons.Script import ARGUMENTS, Action, Alias, AlwaysBuild, Default, Dir, Environment, SConscript

repo_root = Path(Dir("#").abspath)
sys.path.insert(0, str(repo_root / "BuildSystem"))
from Environments import CreateKernelEnvironment, CreateUefiEnvironment, CreateUserEnvironment
from Execution import CreateQemuCommand
from Toolchain import Toolchain
from UserImages import BuildRuntimeObjects, BuildNativeImages, BuildNativeModules
from DriverImages import BuildDriverImage
from BootPackage import WriteBootPackage

configuration = ARGUMENTS.get("Configuration", "Debug")
tests = ARGUMENTS.get("Tests", "Full")
if configuration not in {"Debug", "Release"}:
    raise ValueError("Configuration must be Debug or Release.")
if tests not in {"Full", "Core"}:
    raise ValueError("Tests must be Full or Core.")
architecture = "AMD64"
profile_suffix = "" if tests == "Full" else "/Core"
output_root = f"#Output/{configuration}/{architecture}{profile_suffix}"
toolchain = Toolchain.Load(repo_root)
uefi_environment = CreateUefiEnvironment(repo_root, toolchain, configuration)
kernel_environment = CreateKernelEnvironment(repo_root, toolchain, configuration)
kernel_environment.Append(CPPDEFINES=[("ZOS_INTEGRATION_TESTS", int(tests == "Full"))])
user_environment = CreateUserEnvironment(repo_root, toolchain, configuration)
user_runtime_objects = BuildRuntimeObjects(user_environment, output_root, repo_root)
native_modules = BuildNativeModules(user_environment, output_root, repo_root, tests)
native_images = BuildNativeImages(user_environment, output_root, repo_root, user_runtime_objects, native_modules, tests)
driver_names = ["Edu", "Hello", "PciTest", "Unused"] if tests == "Full" else []
driver_images = [BuildDriverImage(kernel_environment, output_root, repo_root, name, repo_root / "Drivers" / "Tests" / name)[0]
                 for name in driver_names]
boot_package = kernel_environment.Command(target=f"{output_root}/BootModules.zbp", source=driver_images,
                                          action=Action(WriteBootPackage, "Packing boot modules", varlist=["BOOT_MODULE_NAMES"]),
                                          BOOT_MODULE_NAMES=[f"{name}.sys" for name in driver_names])
kernel_environment.Depends(boot_package, "#BuildSystem/BootPackage.py")
loader = SConscript("Boot/UEFI/SConscript", exports={"uefi_environment": uefi_environment, "output_root": output_root,
                                                   "boot_package": boot_package})
kernel = SConscript("Kernel/SConscript", exports={"kernel_environment": kernel_environment, "output_root": output_root,
                                                 "native_images": native_images, "native_modules": native_modules, "tests": tests})
host_execution_environment = os.environ.copy()
host_execution_environment["PATH"] = f"{toolchain.Bin}{os.pathsep}{host_execution_environment.get('PATH', '')}"
host_environment = Environment(tools=[], ENV=host_execution_environment)
host_environment["LLVM_NM"] = str(toolchain.LlvmNm)
host_environment["LLVM_READOBJ"] = str(toolchain.LlvmReadObj)


def CopyFile(target, source, env):
    destination = Path(str(target[0]))
    origin = Path(str(source[0]))
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(origin, destination)
    return 0


def VerifyUefi(target, source, env):
    image = Path(str(source[0]))
    output = subprocess.check_output(
        [env["LLVM_READOBJ"], "--file-headers", str(image)],
        text=True,
        stderr=subprocess.STDOUT,
    )

    required = ("Format: COFF-x86-64", "IMAGE_SUBSYSTEM_EFI_APPLICATION")
    missing = [value for value in required if value not in output]
    if missing:
        print(output)
        raise RuntimeError(f"Invalid UEFI image; missing {missing}")

    stamp = Path(str(target[0]))
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text("UEFI image verified.\n", encoding="utf-8")
    return 0


def VerifyKernel(target, source, env):
    image = Path(str(source[0]))
    headers = subprocess.check_output(
        [env["LLVM_READOBJ"], "--file-headers", str(image)],
        text=True,
        stderr=subprocess.STDOUT,
    )
    symbols = subprocess.check_output(
        [env["LLVM_NM"], "--defined-only", str(image)],
        text=True,
        stderr=subprocess.STDOUT,
    )

    required_headers = ("Format: elf64-x86-64", "Arch: x86_64")
    missing = [value for value in required_headers if value not in headers]

    if missing or "KernelEntry" not in symbols:
        print(headers)
        print(symbols)
        raise RuntimeError("Invalid kernel ELF image or missing KernelEntry symbol.")

    stamp = Path(str(target[0]))
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text("Kernel ELF image verified.\n", encoding="utf-8")
    return 0


def VerifyUserProgram(target, source, env):
    image = Path(str(source[0]))
    headers = subprocess.check_output(
        [env["LLVM_READOBJ"], "--file-headers", "--program-headers", str(image)],
        text=True,
        stderr=subprocess.STDOUT,
    )
    symbols = subprocess.check_output(
        [env["LLVM_NM"], "--defined-only", str(image)],
        text=True,
        stderr=subprocess.STDOUT,
    )

    required_headers = ("Format: elf64-x86-64", "Arch: x86_64")
    missing = [value for value in required_headers if value not in headers]

    if missing or "_start" not in symbols:
        print(headers)
        print(symbols)
        raise RuntimeError("Invalid native user ELF image or missing _start entry.")

    stamp = Path(str(target[0]))
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text("Native user ELF image verified.\n", encoding="utf-8")
    return 0


def VerifyUserModule(target, source, env):
    image = Path(str(source[0]))
    headers = subprocess.check_output([env["LLVM_READOBJ"], "--file-headers", "--program-headers", str(image)], text=True, stderr=subprocess.STDOUT)
    symbols = subprocess.check_output([env["LLVM_NM"], "--defined-only", str(image)], text=True, stderr=subprocess.STDOUT)
    required_headers = ("Format: elf64-x86-64", "Arch: x86_64", "Type: SharedObject")
    if any(value not in headers for value in required_headers) or "__zos_zdl_descriptor" not in symbols:
        print(headers)
        print(symbols)
        raise RuntimeError("Invalid native ZDL image or missing descriptor symbol")
    stamp = Path(str(target[0]))
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text("Native ZDL image verified.\n", encoding="utf-8")
    return 0


def RunQemu(target, source, env):
    command = CreateQemuCommand(repo_root, toolchain, configuration, architecture, tests=tests)

    print("Starting QEMU.")
    print("Press Ctrl+C once to stop the emulator.")

    process = subprocess.Popen(command, start_new_session=True)

    try:
        return_code = process.wait()
    except KeyboardInterrupt:
        print("\nStopping QEMU...")

        try:
            os.killpg(process.pid, signal.SIGINT)
        except ProcessLookupError:
            pass

        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            print("QEMU did not stop after SIGINT; terminating it.")

            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass

            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                print("QEMU did not terminate; killing it.")

                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass

                process.wait()

        print("QEMU stopped.")
        return 0

    if return_code < 0:
        print(f"QEMU exited due to signal {-return_code}.")
        return 0

    return return_code


loader_verification = host_environment.Command(target=f"{output_root}/Verification/UEFI.stamp", source=loader,
                                                 action=Action(VerifyUefi, "Verifying UEFI image $SOURCE"))
kernel_verification = host_environment.Command(target=f"{output_root}/Verification/Kernel.stamp", source=kernel,
                                                 action=Action(VerifyKernel, "Verifying kernel image $SOURCE"))
user_verifications = [host_environment.Command(target=f"{output_root}/Verification/{image.Name}.stamp", source=node,
                                               action=Action(VerifyUserProgram, f"Verifying {image.Name} ELF $SOURCE"))
                      for image, node in native_images]
module_verifications = [host_environment.Command(target=f"{output_root}/Verification/{module.Name}.stamp", source=node,
                                                  action=Action(VerifyUserModule, f"Verifying {module.Name} ZDL $SOURCE"))
                        for module, node in native_modules]
staged_loader = host_environment.Command(target=f"{output_root}/ESP/EFI/BOOT/BOOTX64.EFI", source=loader,
                                         action=Action(CopyFile, "Staging $TARGET"))
staged_kernel = host_environment.Command(target=f"{output_root}/ESP/zOS/Kernel.elf", source=kernel,
                                         action=Action(CopyFile, "Staging $TARGET"))
staged_package = host_environment.Command(target=f"{output_root}/ESP/zOS/BootModules.zbp", source=boot_package,
                                          action=Action(CopyFile, "Staging $TARGET"))
ovmf_variables = host_environment.Command(target=f"{output_root}/Firmware/OVMF_VARS.fd", source=str(toolchain.OvmfVariablesTemplate),
                                          action=Action(CopyFile, "Preparing OVMF variable store $TARGET"))
verification = [loader_verification, kernel_verification, *user_verifications, *module_verifications]
build_products = [*verification, staged_loader, staged_kernel, staged_package]
Default(build_products)
Alias("build", build_products)
Alias("verify", verification)
Alias("debug-build", [*build_products, ovmf_variables])
run = host_environment.Alias("run", [*build_products, ovmf_variables], Action(RunQemu, "Running zOS under QEMU"))
AlwaysBuild(run)
