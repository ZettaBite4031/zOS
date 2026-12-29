<div align="center">

# zOS

### A modern, from-scratch operating system for AMD64

**UEFI-native · C++23 · NT-inspired · Built to become a real desktop operating system**

![Architecture](https://img.shields.io/badge/architecture-AMD64-4B6B88?style=flat-square)
![Firmware](https://img.shields.io/badge/firmware-UEFI-4B6B88?style=flat-square)
![Language](https://img.shields.io/badge/language-C%2B%2B23-4B6B88?style=flat-square)
![Build](https://img.shields.io/badge/build-SCons-4B6B88?style=flat-square)
![Toolchain](https://img.shields.io/badge/toolchain-LLVM%2022.1.8-4B6B88?style=flat-square)
![Status](https://img.shields.io/badge/status-native%20security%20foundation-C88A36?style=flat-square)

</div>

---

zOS is a from-scratch, general-purpose operating system for modern AMD64 machines.

It is not a Unix clone, a Linux distribution, or a Windows reimplementation. zOS takes strong architectural inspiration from Windows NT: a distinction between low-level kernel mechanisms and higher-level policy, process and object models, handle-based resources, layered I/O, and user-mode system services. Inspiration is not binary compatibility, and the native zOS architecture must remain its own.

> Build an operating system that can eventually be used as an everyday desktop, without inheriting Unix as its native personality or depending on Microsoft to provide a Windows-style experience.

zOS is experimental. The kernel now boots through UEFI, sets up its own physical and virtual memory environment, initializes modern interrupt and time facilities, schedules kernel and user threads, and runs multiple independently loaded native ELF64 programs. A program can exit normally or trigger a fatal page fault without halting the kernel or unrelated processes.

## Current milestone

**Eras I–III are complete through Step 26 and the Era III cleanup.** Native applications and services run with explicit identities and capabilities. **In progress: Step 27, native module loading**, beginning Era IV. The initial ZDL implementation awaits boot acceptance. See the [security contract](Documentation/Security.md) and [module entry conditions](Documentation/Modules.md).

Implemented and exercised in single-CPU QEMU/OVMF:

- UEFI x64 boot, static kernel ELF loading, versioned handoff, physical/virtual memory, guarded stacks, and a freestanding C++ allocation/runtime foundation
- ACPI/MADT discovery, CPU features, Local APIC/x2APIC where available, PIC quiescence, monotonic time, and timer preemption
- Kernel/user threads, isolated process address spaces, contained synchronous user faults, and recorded normal exits
- Native 17-call syscall ABI, static user ELF loading, C++ startup/destruction, and independently running native programs
- Typed objects, checked process handles/rights, nonreusable identities, and safe exhausted-generation retirement
- Blocking events, semaphores, mutexes, timers, shared sections, and bounded native IPC with kernel-stamped sender identity
- Supervised user-mode services, immutable tokens/default-deny policies, explicit initial delegation, user-copy checks, resource budgets, and eager legacy FP state isolation
- BSP allocator serialization under preemption, explicit mutex abandonment on owner exit/fault, reproducible policy/tool tests, and Debug/Release Full/Core boot profiles

The kernel retains process/image/stack resources after termination. SMP, multiple user threads per process, general reaping, validated module loading, public exec/service discovery, filesystems, disk drivers, networking, and desktop facilities remain future work. This is an experimental foundation with tested boundaries, not a general-purpose sensitive-workload environment.

## Design principles

### zOS stays zOS

Compatibility is a major long-term goal, but foreign operating systems must not define the native kernel architecture. Eventually, foreign APIs and ABIs should translate onto native zOS facilities at the highest practical layer.

> Foreign API or ABI → translate once → native zOS API.

See [Native Compatibility](Documentation/Compatibility.md).

### Modern first

The primary path targets UEFI, GPT, PCI Express ECAM, x2APIC where available, MSI/MSI-X, NVMe, xHCI, ACPI, and AMD64 protections such as NX, SMEP, SMAP, and PCID where supported. Some are currently used; others are future driver/platform milestones. Legacy mechanisms may exist as isolated compatibility or bring-up fallbacks, not as the platform-independent design center.

### Architecture before convenience

A feature is not finished merely because it works once. Ownership, dependency direction, lifetime, failure behavior, and a credible expansion path matter. Temporary scaffolding is acceptable when it is localized and explicit.

### Files represent concepts; directories represent ownership

Avoid both giant catch-all files and tiny abstractions created only to satisfy a pattern. A file should represent a concept you would naturally search for by name; a directory should represent a meaningful subsystem boundary.

### Freestanding C++ without pretending it is C

The kernel is C++23 with no assumption of a hosted runtime, RTTI, or exceptions. Modern language features are welcome when their runtime and ownership costs are understood. The early user runtime is separate from the kernel runtime, and neither is yet a complete libc or standard library.

## Architectural direction

```text
User-mode applications · services · runtimes · compatibility
                          ↓
      Executive facilities: objects · memory · I/O · security
                          ↓
       Kernel mechanisms: scheduling · dispatch · interrupts
                          ↓
      Platform: AMD64 · ACPI · APIC · paging · device support
```

The design is NT-inspired and hybrid rather than Unix-derived or a purity-driven microkernel. Privileged user-mode services will own policy where practical; the kernel retains mechanisms that require its protection boundary.

See [Architecture](Documentation/Architecture.md) and [Driver and I/O Direction](Documentation/DriverAndIO.md).

## Repository layout

```text
ABI/                         Shared native values and contracts
Boot/UEFI/                   Firmware loader and handoff
Boot/Protocol.hpp            Firmware-independent boot protocol
BuildSystem/                 Target environments, toolchain, image registry, QEMU
Shared/Executables/          ELF64 format and bounded structural admission
Documentation/               Current contracts and long-term direction
Kernel/
  Architecture/AMD64/        CPU entry, descriptors, interrupts, paging
  Boot/                      Handoff validation and internalization
  Devices/                   Device identity, interfaces, MMIO, and DMA
  Drivers/                   Privileged driver loading, selection, and binding
  Diagnostics/               Kernel diagnostics
  Executables/               Static ELF loading and image views
  Initialization/            Dependency ordering and bootstrap orchestration
  IPC/                       Bounded ports and native message calls
  Memory/                    Physical/virtual allocation, heap, sections, user copy
  Modules/                   Native user module linking and repository
  Objects/                   Identity, references, handles, valid rights
  Platform/                  ACPI, HPET, platform initialization
  Processes/                 Lifecycle, tokens, isolated launching
  Scheduling/                Threads and BSP scheduler
  Security/                  Immutable identity, policy, capability acquisition
  Services/                  Service startup, policy, and supervision
  Synchronization/           Wait queues, events, semaphores, mutexes, timers
  Tests/Integration/         Cases and private long-lived fixtures
  Time/                      Monotonic clock and scheduling timer
  Runtime/                   Kernel C++/memory support and permanent entry
  Userspace/                 Native entry/fault-policy initialization
Drivers/Tests/               Boot-selected hardware and driver fixtures
User/Runtime/                Native user startup and API wrappers
User/Services/               Built-in service programs
User/Tests/                  Regression executables and module fixtures
User/Modules/                Shared native module linker layout
Tools/                       Setup, verification, smoke, and source accounting
```

See [Code style](Documentation/Style.md) for source organization and formatting conventions.

## Development environment

The tested development host is **Ubuntu 22.04 under WSL2**, with the repository stored in the WSL Linux filesystem (for example, `~/Projects/zOS`). The setup script configures a repository-local LLVM **22.1.8** and SCons **4.10.1** toolchain.

```bash
chmod +x Tools/SetupDevEnv.sh
./Tools/SetupDevEnv.sh
./Tools/SetupDevEnv.sh --verify-only
```

## Building, running, and testing

```bash
./Build.py build
./Build.py build -j8
./Build.py build Configuration=Release
./Build.py verify
./Build.py run
./Build.py debug
python3 Tools/SmokeTest.py --configuration Debug
python3 Tools/SmokeTest.py --configuration Release
./Build.py clean
```

Outputs live under `Output/<Configuration>/AMD64/`. The smoke test builds the selected configuration/profile, starts QEMU headlessly, retains the complete boot log, and requires the selected milestones with no fatal diagnostic. Unexpected emulator exits fail; the boot deadline is a failure limit. Successful boots terminate after all milestones and a short runtime observation. Each verification run retains its logs and results under `Output/Verification/`. Run `python3 Tools/Verify.py --tests Full Core` for host checks and both Debug/Release profiles. The default full suite includes the Era III security and cleanup regressions.

See [Development](Documentation/Development.md).

## Long-term direction

```text
Execution foundation (complete)
        ↓
Native userspace / First City (complete)
        ↓
Objects · handles · synchronization · shared memory · IPC · services · security (complete)
        ↓
Modules · drivers · storage · filesystems · networking
        ↓
Everyday hardware · desktop · accelerated graphics
        ↓
Native app platform · Windows/Linux compatibility
        ↓
Installer · updates · recovery · hardening · daily-driver zOS
```

Storage-critical drivers should eventually be available from a small boot-module package; the full driver repository will become available after mounting a system volume. Filesystems will start with existing formats such as RAMFS, FAT and exFAT, with NTFS later. A custom native filesystem is deliberately not an early milestone. Graphics will progress from a basic display path to a user-mode graphics stack and hardware acceleration.

## Documentation

- [Architecture](Documentation/Architecture.md)
- [Long-term Roadmap](Documentation/Roadmap.md)
- [Development](Documentation/Development.md)
- [Security](Documentation/Security.md)
- [Native Module Contract](Documentation/Modules.md)
- [Native Compatibility](Documentation/Compatibility.md)
- [Driver, Storage, Networking, and Graphics Direction](Documentation/DriverAndIO.md)

Documentation must distinguish **implemented**, **next**, and **long-term design**. Future plans are not current capabilities.

## Project maturity

zOS is experimental software. Do not trust it with important data, security-sensitive workloads, or valuable bare-metal machines. QEMU/OVMF remains the primary bring-up environment, with real hardware introduced deliberately as drivers, storage, I/O, and recovery mature.

## Contributing

zOS is primarily a personal operating-system project in an active architectural phase. Technical discussion, review, experiments, and careful contributions are welcome. Please preserve modern-first design, explicit ownership, subsystem boundaries, freestanding portability, reproducible tooling, native zOS abstractions, and compatibility through translation rather than architectural takeover.

---

<div align="center">

### Built from first principles, one boundary at a time.

**Make it work. Make the boundary correct. Then make it bigger.**

</div>
