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
from UserImages import BuildRuntimeObjects

configuration = ARGUMENTS.get("Configuration", "Debug")
if configuration not in {"Debug", "Release"}:
    raise ValueError("Configuration must be Debug or Release.")

architecture = "AMD64"
output_root = f"#Output/{configuration}/{architecture}"
toolchain = Toolchain.Load(repo_root)

uefi_environment = CreateUefiEnvironment(repo_root, toolchain, configuration)
kernel_environment = CreateKernelEnvironment(repo_root, toolchain, configuration)
user_environment = CreateUserEnvironment(repo_root, toolchain, configuration)
user_runtime_objects = BuildRuntimeObjects(user_environment, output_root, repo_root)

loader = SConscript(
    "Boot/UEFI/SConscript",
    exports={"uefi_environment": uefi_environment, "output_root": output_root},
)
first_user_program = SConscript(
    "User/FirstProgram/SConscript",
    exports={"user_environment": user_environment, "output_root": output_root, "user_runtime_objects": user_runtime_objects},
)
city_user_programs = SConscript(
    "User/CityPrograms/SConscript",
    exports={"user_environment": user_environment, "output_root": output_root, "user_runtime_objects": user_runtime_objects},
)
object_test_program = SConscript(
    "User/ObjectTest/SConscript",
    exports={"user_environment": user_environment, "output_root": output_root, "user_runtime_objects": user_runtime_objects},
)
wait_test_program = SConscript(
    "User/WaitTest/SConscript",
    exports={"user_environment": user_environment, "output_root": output_root, "user_runtime_objects": user_runtime_objects},
)
section_test_program = SConscript(
    "User/SectionTest/SConscript",
    exports={
        "user_environment": user_environment,
        "output_root": output_root,
        "user_runtime_objects": user_runtime_objects,
    },
)
ipc_test_program = SConscript(
    "User/IPCTest/SConscript",
    exports={
        "user_environment": user_environment,
        "output_root": output_root,
        "user_runtime_objects": user_runtime_objects,
    },
)
system_service_program = SConscript(
    "User/SystemService/SConscript",
    exports={
        "user_environment": user_environment,
        "output_root": output_root,
        "user_runtime_objects": user_runtime_objects,
    },
)
service_client_program = SConscript(
    "User/ServiceClient/SConscript",
    exports={
        "user_environment": user_environment,
        "output_root": output_root,
        "user_runtime_objects": user_runtime_objects,
    },
)
security_probe_program = SConscript(
    "User/SecurityProbe/SConscript",
    exports={
        "user_environment": user_environment,
        "output_root": output_root,
        "user_runtime_objects": user_runtime_objects,
    },
)
kernel = SConscript(
    "Kernel/SConscript",
    exports={
        "kernel_environment": kernel_environment,
        "output_root": output_root,
        "first_user_program": first_user_program,
        "city_user_programs": city_user_programs,
        "object_test_program": object_test_program,
        "wait_test_program": wait_test_program,
        "section_test_program": section_test_program,
        "ipc_test_program": ipc_test_program,
        "system_service_program": system_service_program,
        "service_client_program": service_client_program,
        "security_probe_program": security_probe_program,
    },
)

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


def RunQemu(target, source, env):
    command = CreateQemuCommand(repo_root, toolchain, configuration, architecture)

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


loader_verification = host_environment.Command(
    target=f"{output_root}/Verification/UEFI.stamp",
    source=loader,
    action=Action(VerifyUefi, "Verifying UEFI image $SOURCE"),
)
kernel_verification = host_environment.Command(
    target=f"{output_root}/Verification/Kernel.stamp",
    source=kernel,
    action=Action(VerifyKernel, "Verifying kernel image $SOURCE"),
)
user_program_verification = host_environment.Command(
    target=f"{output_root}/Verification/FirstProgram.stamp",
    source=first_user_program,
    action=Action(VerifyUserProgram, "Verifying native user image $SOURCE"),
)
city_user_verifications = [
    host_environment.Command(
        target=f"{output_root}/Verification/City{role}.stamp",
        source=city_user_programs[role],
        action=Action(VerifyUserProgram, f"Verifying City {role} ELF $SOURCE"),
    )
    for role in ("Exit", "Fault", "Survivor")
]
object_test_verification = host_environment.Command(
    target=f"{output_root}/Verification/ObjectTest.stamp",
    source=object_test_program,
    action=Action(VerifyUserProgram, "Verifying Step 21 object-handle ELF $SOURCE"),
)
wait_test_verification = host_environment.Command(
    target=f"{output_root}/Verification/WaitTest.stamp",
    source=wait_test_program,
    action=Action(VerifyUserProgram, "Verifying Step 22 waitable-object ELF $SOURCE"),
)
section_test_verification = host_environment.Command(
    target=f"{output_root}/Verification/SectionTest.stamp",
    source=section_test_program,
    action=Action(
        VerifyUserProgram,
        "Verifying Step 23 shared-section ELF $SOURCE",
    ),
)
ipc_test_verification = host_environment.Command(
    target=f"{output_root}/Verification/IPCTest.stamp",
    source=ipc_test_program,
    action=Action(
        VerifyUserProgram,
        "Verifying Step 24 native IPC ELF $SOURCE",
    ),
)
system_service_verification = host_environment.Command(
    target=f"{output_root}/Verification/SystemService.stamp",
    source=system_service_program,
    action=Action(
        VerifyUserProgram,
        "Verifying Step 25 system service ELF $SOURCE",
    ),
)
service_client_verification = host_environment.Command(
    target=f"{output_root}/Verification/ServiceClient.stamp",
    source=service_client_program,
    action=Action(
        VerifyUserProgram,
        "Verifying Step 25 service client ELF $SOURCE",
    ),
)
security_probe_verification = host_environment.Command(
    target=f"{output_root}/Verification/SecurityProbe.stamp",
    source=security_probe_program,
    action=Action(VerifyUserProgram, "Verifying security probe ELF"),
)

staged_loader = host_environment.Command(
    target=f"{output_root}/ESP/EFI/BOOT/BOOTX64.EFI",
    source=loader,
    action=Action(CopyFile, "Staging $TARGET"),
)
staged_kernel = host_environment.Command(
    target=f"{output_root}/ESP/zOS/Kernel.elf",
    source=kernel,
    action=Action(CopyFile, "Staging $TARGET"),
)
ovmf_variables = host_environment.Command(
    target=f"{output_root}/Firmware/OVMF_VARS.fd",
    source=str(toolchain.OvmfVariablesTemplate),
    action=Action(CopyFile, "Preparing OVMF variable store $TARGET"),
)

build_products = [
    loader_verification,
    kernel_verification,
    user_program_verification,
    *city_user_verifications,
    object_test_verification,
    wait_test_verification,
    section_test_verification,
    ipc_test_verification,
    system_service_verification,
    service_client_verification,
    security_probe_verification,
    staged_loader,
    staged_kernel,
]

Default(build_products)
Alias("build", build_products)
Alias("verify", [
    loader_verification,
    kernel_verification,
    user_program_verification,
    *city_user_verifications,
    object_test_verification,
    wait_test_verification,
    section_test_verification,
    ipc_test_verification,
    system_service_verification,
    service_client_verification,
    security_probe_verification,
])

Alias("debug-build", [*build_products, ovmf_variables])

run = host_environment.Alias(
    "run",
    [*build_products, ovmf_variables],
    Action(RunQemu, "Running zOS under QEMU"),
)
AlwaysBuild(run)
