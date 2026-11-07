# Development

This is the development workflow after Step 26 and the Era III cleanup. Native module loading is the next feature milestone.

## Host and toolchain

The supported setup is x86-64 Ubuntu 22.04, including WSL2. Keep the repository in the Linux filesystem rather than under `/mnt/` for reliable build performance. Python **3.10 or newer** is required, including for Source Atlas's slotted dataclasses. An activated Conda environment may supply Python for host tools, but setup creates the repository-local SCons environment with Ubuntu's `/usr/bin/python3`.

```bash
./Tools/SetupDevEnv.sh
python3 Tools/VerifyDevEnv.py
./Tools/SetupDevEnv.sh --verify-only
```

Setup pins **LLVM 22.1.8** and **SCons 4.10.1**, installs host packages, creates `.zos/Toolchain/bin`, discovers a matching 2 MiB/4 MiB OVMF code/variables pair, and records manifest schema 1. Newly downloaded LLVM archives must match the pinned SHA-256 digest and pass release-signature verification before extraction. Firmware code and variables are selected together, not independently across incompatible sizes.

`Toolchain.Load` validates manifest structure, configured files, and firmware pairing for build/run operations. `VerifyDevEnv.py` additionally executes the configured facade tools and validates actual LLVM/SCons versions and Python minimum; it does not infer tool versions from PATH or trust reported manifest strings. Setup's verification path invokes that same verifier. QEMU/OVMF versions are recorded by setup but are supplied by the host distribution rather than exact release pins.

## Build, run, and debug

```bash
./Build.py build
./Build.py verify
./Build.py run
./Build.py debug
./Build.py build Configuration=Release
./Build.py debug Configuration=Debug Tests=Core GdbPort=1234
```

Debug adds `-O0 -g -fno-omit-frame-pointer`; Release adds `-O2 -g` and retains debug symbols. Both support C++23 and explicitly supported C17 translation units. Target, freestanding, warning, red-zone, and SIMD restrictions are shared through `CCFLAGS` where appropriate; language-specific flags stay in `CFLAGS`/`CXXFLAGS`.

UEFI builds use the Microsoft x64 ABI and COFF/EFI subsystem. Kernel/native user images use ELF64 AMD64 and the SysV C++ ABI. Kernel code has no hosted runtime, RTTI, exceptions, red zone, or compiler FP/SIMD register use. The user runtime has its own startup and memory primitives. Ordinary kernel `new` failure is fatal; deliberate recoverable allocation uses the explicit fallible interfaces.

`BuildSystem/UserImages.py` is the single image registry. It determines source directories, variant definitions, symbol names, verification, and embedding order. Relative source paths and original extensions remain in object names, so nested `Main.cpp` files and `Foo.c`/`Foo.cpp` cannot silently overwrite each other. Per-program SConscript files are no longer needed.

## Profiles and outputs

`Tests=Full` remains the default. Its output root is `Output/<Configuration>/AMD64/`. `Tests=Core` uses `Output/<Configuration>/AMD64/Core/`, preventing profile switching from reusing the wrong kernel or firmware store.

Full builds include FirstProgram, CityExit/CityFault/CitySurvivor, ObjectTest, WaitTest, SectionTest, IPCTest, SystemService, ServiceClient, and SecurityProbe. Core builds embed only SystemService, omit integration sources, and retain foundational initialization/self-checks and service startup. Core is an explicit development profile, not production readiness.

Each output root contains:

```text
Boot/UEFI/BOOTX64.EFI
Kernel/Kernel.elf
Kernel/Generated/UserImages.cpp
User/<Image>/<Image>.elf
Verification/*.stamp
ESP/EFI/BOOT/BOOTX64.EFI
ESP/zOS/Kernel.elf
Firmware/OVMF_VARS.fd
Smoke/Boot.log
Debug/Qemu.log
```

Firmware stores are prepared on run/debug/smoke. `Debug/Qemu.log` is produced by the debugger workflow; `Smoke/Boot.log` retains the complete headless transcript. `.zos/`, output files, SCons signatures, Python caches, and editor-local files are not repository source.

## Acceptance workflow

```bash
python3 Tools/Verify.py --host-only
python3 Tools/Verify.py --tests Full Core
```

The first command needs a host C++23 compiler and runs Python/SCons/shell syntax checks, host tooling regressions, and the production security-policy suite at `-O0` and `-O2` with undefined-behavior/bounds sanitizers. The configured Clang facade is preferred when available; `CXX` or `--cxx g++` selects an explicit host compiler command.

The second additionally validates actual pinned tool versions, then builds, verifies image formats, and boots both Debug/Release profiles. `--configuration Debug` selects one configuration; `--timeout 45` permits a slower emulator. `--skip-environment-check` explicitly skips version validation for a development experiment; record the actual tool versions, and do not label that run pinned-toolchain acceptance.

Individual checks remain available:

```bash
python3 Tools/TestSecurityPolicy.py --sanitize
python3 Tools/Tests/Tooling.py
python3 Tools/SmokeTest.py --configuration Debug --tests Full --timeout 30
python3 Tools/SmokeTest.py --configuration Release --tests Core --timeout 30
```

Smoke builds the matching profile unless `--skip-build` is given. Success requires all selected milestones, no fatal diagnostic, and a guest that remains alive through the finite deadline. Any unexpected QEMU exit, including exit status zero, fails because no normal shutdown protocol currently exists. The test terminates its emulator process group at the deadline and keeps the full log; terminal output is only a tail.

Format verification establishes EFI/ELF target/subsystem and required entry symbols. It does not execute the guest. Full kernel regressions additionally cover allocators and preemption pressure, section bounds/quotas and permissions, safe handle generation retirement, typed/rights checks, blocking/wake behavior, normal/faulting mutex owner death and late waiters, native IPC/services, hostile identity/buffer/capability probes, legacy FP isolation, and fault containment.

The committed GitHub workflow runs the selected Debug/Release Full/Core matrix with pinned action revisions and retains setup/verification/boot logs. A locally passing run does not mean the remote workflow has already executed. Keep hardware/SMP coverage separate from this single-CPU QEMU matrix.

## Organization and coding rules

- Use four spaces, attached braces, PascalCase types/APIs/public record fields, `m_` private fields, and snake_case locals/parameters. Match neighboring compact signatures, one-line accessors, and early guards. Break expressions when clarity requires it; do not mechanically inflate them.
- Use `.hpp`/`.cpp` concept names within ownership directories. `Semaphore.cpp` implements semaphores; avoid generic utility drawers, speculative interfaces, and one-method file proliferation.
- Prefer explicit dependencies, ownership tokens, typed error enums, `noexcept` boundaries, and `[[nodiscard]]` results where dropping a result loses useful state/error information. Use modern freestanding C++ when its runtime cost and lifetime are understood.
- Preserve typed addresses and checked arithmetic at boundaries. Do not turn kernel pointers or caller-provided identity claims into public authorization APIs.
- Treat every user program and service as compromised-capable. Initial delegation, later capability use, process termination, object reference lifetime, and actual reclamation are different contracts.
- Keep BSP interrupt exclusion explicit. No allocation path may block/schedule while holding it; enabling SMP or concurrent user threads requires new synchronization, TLB, and user-copy rules first.
- Use UTF-8/LF, terminal newlines, and clean trailing whitespace. `.editorconfig` records mechanical rules; no repository-wide reflow is required.

Integration fixtures live privately beside their tests and retain scheduler-referenced objects. `KernelRuntime` owns permanent subsystem state. New tests belong at the narrowest useful boundary, with full boots for entry/ABI/scheduling/memory changes and focused host tests for pure policy/tool behavior. Keep runtime invariant failures active when a profile omits integration examples.

## Documentation and commits

A change is complete when code, relevant failure tests, and implemented-state documentation agree. Update Architecture, Security, Development, and the README when their contracts change. Roadmap numbers describe feature milestones, not commits. Planned module/driver/compatibility behavior must remain labeled as planned.

Use concise imperative commit titles and reviewer-oriented descriptions. Separate behavior changes from mechanical hygiene where practical. Do not create an arbitrary project license during cleanup; licensing remains an explicit maintainer decision before expanding external contributions.

## Source accounting

```bash
python3 Tools/SourceAtlas.py
python3 Tools/SourceAtlas.py --area kernel --depth 3
python3 Tools/SourceAtlas.py --format json --snapshot .zos/source-baseline.json
python3 Tools/SourceAtlas.py --compare .zos/source-baseline.json
```

Source Atlas distinguishes physical code/comment/blank lines, overlays mixed lines without double-counting, and groups by subsystem ownership. Counts are maintenance evidence, not a reason to split cohesive files or reward compressed code.
