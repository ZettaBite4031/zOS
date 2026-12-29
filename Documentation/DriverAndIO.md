# Driver, Storage, Networking, and Graphics Direction

This document records the current boot-driver contract and long-term driver and I/O decisions. Most general-purpose I/O infrastructure is still planned.

## Implemented boot-driver lifecycle (IV-H)

Native ABI v6 SYS drivers are authenticated boot-package members, not a security sandbox. The registry copies catalog descriptors before reclaiming package storage. Selection precedes dependency-ordered activation: catalogued images become loading and active, failed, or dependency-failed. Unselected images remain catalogued. Invalid catalog/dependency graphs still reject the package; an ordinary driver entry or device binding rejection does not terminate unrelated bindings.

A device progresses from discovered to resources-ready, binding, and bound, or to a terminal failed state with a reason. Publication occurs only after AddDevice, optional instance probe, typed interface validation, and acquisition of the exclusive resource lease. On failure after successful AddDevice, RemoveDevice must retire the private driver instance before the kernel closes the lease. Rejected AddDevice returns zero context. If teardown cannot establish DMA quiescence or revoke resources, the kernel halts rather than releasing possibly live backing.

Each immutable device-manager slot has a stable registry-owned ResourceSession and callback table. Drivers may retain the table for the entire bound lifetime. MMIO, configuration ownership, and coherent DMA backing can persist across callbacks; an individual driver may also release its BAR or DMA allocation early. Resource callbacks serialize mutations under the existing BSP interrupt-exclusion contract. No general runtime detach/unload, hotplug, concurrent I/O, or reference-draining interface revocation is implemented yet; bound leases and images are permanent for this boot.

Only a trusted driver explicitly declaring `IdlePciEndpoint` admits destructive BAR sizing and PCI command-register custody. This declaration is a contract that the endpoint is idle and no other firmware/OS owner remains; it is not proof of hardware quiescence or a complete PCI resource allocator. No vendor/product IDs are embedded in the operational resource lease. DMA admission is explicit: a descriptor supplies the address limit, translation policy, and a verified executable DmaIdle callback. Physical DMA without remapping requires the separate AllowUntranslated opt-in. Disabling bus mastering requires the device-specific idle callback, and revocation precedes backing release. The current VT-d implementation still admits only the controlled root-bus fixture domains, and allocation supports a single bounded DMA buffer and BAR mapping per lease.

Diagnostic v1 has its own typed operation payload; block, network and graphics interface IDs do not imply usable contracts. The Full suite exercises rejection rollback, duplicate lease denial, translated DMA isolation, and a PCI test driver that retains BAR access and queries it after the original package pages are overwritten. Core omits these fixtures. IV-I will generalize DMA/IOMMU ownership, interrupts and asynchronous request semantics.


The current native process/object/service foundation is through Step 26 and the Era III cleanup. Future work described here must preserve the [security contract](Security.md) and satisfy the [module admission/ABI contract](Modules.md) where relevant. Caller identity comes from kernel execution context, and translation or driver metadata grants no implicit authority.

## Driver philosophy

Drivers should be loadable modules selected from hardware and dependency information.

Higher layers should consume standardized device capabilities rather than know specific vendor implementations.

Examples:

```text
Intel Ethernet driver → NetworkAdapter
NVMe driver           → BlockDevice
AMD GPU driver        → GraphicsAdapter
USB HID driver        → InputDevice
audio driver          → AudioDevice
```

A networking stack should not need an Intel-specific branch. A compositor should not need to know whether an adapter is AMD, Intel, NVIDIA, VirtIO, or something obscure.

## Driver modules

Kernel drivers should use a distinct privileged module type even if they share lower-level loader machinery with native DLLs.

A future driver manifest may contain:

```text
Name
Version
Driver ABI version
Dependencies
Hardware match rules
Provided interfaces
Required privileges/capabilities
```

The exact on-disk extension and manifest schema are not fixed yet.

The important architectural requirement is that drivers are not permanently compiled into the kernel merely because early bring-up made that convenient.

## Boot-critical modules

Dynamic storage drivers create a chicken-and-egg problem:

> The driver needed to read the system disk cannot be loaded from the system disk.

The planned solution is a small boot-module package loaded by UEFI alongside the kernel.

Conceptually:

```text
BOOTX64.EFI
Kernel.elf
BootModules package
```

The package contains only enough machinery to reach the system volume, such as the required storage-controller, bus, and filesystem modules.

After the system volume is mounted, zOS switches to the complete on-disk module repository and resolves the remaining hardware.

Step 29 defines the initial version of this container as `BootModules.zbp`. The format is little-endian, with a 40-byte header, 64-byte directory entries, 16-byte aligned image payloads, and a maximum of 64 modules and 16 MiB. The package contains unmodified SYS images; the kernel retains responsibility for privileged image admission, relocation, and initialization.

The development build pins the exact package SHA-256 digest in the UEFI loader. This rejects unexpected package contents assuming the loader and firmware are trusted; it is not a production signing policy or an authenticated boot chain. The Full profile selects Hello.sys, while Core selects an empty package. Boot protocol V3 describes the package's separately reserved physical storage and exact byte length. Once the selected modules have copied their images, the kernel releases that storage.

## Pre-user hardware resolution

Before user setup/login, the system should:

```text
discover machine capabilities
        ↓
enumerate installed hardware
        ↓
identify boot-critical devices
        ↓
load boot-module dependency graph
        ↓
mount system volume
        ↓
open full driver repository
        ↓
resolve remaining required drivers
        ↓
start system services
        ↓
start user session
```

The goal is to load the minimum useful module set, not every driver installed on disk.

Drivers may be demand-loaded later when hardware or a subsystem actually needs them.

## Standard device interfaces

Interfaces should be explicit and versioned.

A consumer asks for a capability such as:

```text
BlockDevice v2
NetworkAdapter v1
GraphicsAdapter v3
```

rather than downcasting a generic object to a vendor-specific driver class.

Driver and kernel interface versions should be negotiated explicitly so kernel internals can evolve without silently breaking every driver.

## DMA and IOMMU

DMA must become a first-class I/O concern before real high-throughput devices are trusted.

The long-term design should include:

- explicit DMA buffer ownership
- addressability constraints
- scatter/gather descriptions
- cache/coherency rules
- device-visible mappings
- IOMMU isolation where supported

Drivers should not receive unrestricted physical-memory access merely because that is easy during bring-up.

## Storage

Storage should be layered:

```text
filesystem
    ↓
volume
    ↓
partition
    ↓
BlockDevice
    ↓
NVMe / VirtIO / SATA / USB implementation
```

The first filesystem work should use a RAM-backed test block device so filesystem bugs can be separated from DMA/controller bugs.

Likely progression:

```text
RAM block device
VirtIO-block
NVMe
```

NVMe is the preferred first major real-hardware storage target.

## Filesystems

The generic filesystem layer should expose native zOS concepts rather than Unix VFS terminology.

The intended progression is:

```text
RAMFS
FAT32
FAT12 / FAT16
system-volume integration
exFAT
NTFS
```

FAT variants should share an implementation where sensible.

NTFS is a major later milestone because full support requires substantially more than parsing directory entries.

A custom zOS filesystem is intentionally postponed until the operating system has real experience with caching, writeback, application workloads, package management, permissions, recovery, and compatibility workloads.

## Networking

Networking comes after the system can load normal drivers from its mounted system volume.

The first adapter should be virtual and predictable:

```text
VirtIO-net
```

Then build upward:

```text
Ethernet
ARP
IPv4
ICMP
UDP
DHCP
DNS
TCP
native socket/network API
```

`ping` is a useful early victory condition. Downloading data by hostname over TCP is the more meaningful one.

A first physical Ethernet driver should target common, well-documented hardware.

Wi-Fi is a separate major milestone because it adds 802.11 state, authentication, encryption, firmware, regulatory behavior, roaming, and power management.

## USB, input, audio, and power

After the general driver model, storage, and networking are healthy, everyday hardware support can expand into:

- xHCI USB
- USB HID
- keyboard/mouse/gamepad input
- ACPI power management
- battery and device power states
- audio
- Bluetooth

These are not secondary polish. They are part of the path from "kernel" to "computer someone can live in."

## Basic display

Graphics must have a safe fallback.

The first display path should preserve or establish a simple framebuffer using UEFI GOP information.

Without an accelerated driver, zOS should still be able to offer:

```text
basic display
software rendering
desktop compositor
```

A missing vendor GPU driver should degrade performance and capabilities, not produce a black screen.

## Accelerated graphics split

Modern graphics should use a split architecture.

```text
Application
    ↓
Vulkan / OpenGL / native graphics API
    ↓
user-mode GPU implementation
    ↓
zOS GPU interface
    ↓
hardware-facing graphics system driver
    ↓
GPU
```

The user-mode implementation is extremely important.

It may own:

- shader compilation
- pipeline creation
- descriptors
- resource layouts
- command-buffer construction
- GPU-specific packet generation
- API semantics
- performance policy

The system/kernel-facing driver owns privileged hardware concerns such as:

- PCI/MMIO ownership
- firmware
- interrupts
- DMA
- GPU virtual-memory machinery
- queues/engines
- fences
- reset/recovery
- display hardware
- power transitions

The kernel should not need to understand vendor command-buffer contents merely to schedule them.

## Graphics policy belongs to zOS

The generic zOS graphics layer should own policy where practical:

- process/context ownership
- GPU scheduling
- memory accounting
- residency
- synchronization
- isolation
- presentation
- timeout detection and recovery

Vendor drivers describe what hardware can do and implement how to do it.

zOS decides how resources are shared.

## GPU virtual memory

Processes should eventually have isolated GPU address spaces just as they have isolated CPU address spaces.

The generic system should deal in logical GPU mappings; the vendor system driver translates those operations into the GPU's actual page-table format.

## Graphics bring-up order

Preferred progression:

```text
UEFI GOP framebuffer
        ↓
software graphics
        ↓
window server/compositor
        ↓
generic zOS graphics kernel/interface
        ↓
VirtIO-GPU
        ↓
user-mode driver interface
        ↓
Mesa integration where practical
        ↓
real AMD / Intel / NVIDIA drivers
```

VirtIO-GPU should validate the architecture before real GPU complexity is introduced.

## Open-source references

When real GPU work begins, existing implementations should be studied for architecture and hardware behavior.

Useful families include:

- Windows WDDM documentation
- Linux DRM
- Mesa user-mode drivers
- AMDGPU / RADV
- Intel xe / ANV
- Nouveau / NVK
- NVIDIA open kernel modules
- Fuchsia Magma
- smaller open stacks such as V3D/V3DV, Freedreno/Turnip, and Panfrost/PanVK

zOS should learn from them without allowing another operating system's driver framework to become the zOS driver framework by default.

## Recovery

Driver interfaces should be designed with failure in mind.

For graphics in particular, the desired long-term behavior is:

```text
GPU hang
   ↓
detect timeout
   ↓
stop submissions
   ↓
reset engine or adapter
   ↓
invalidate/rebuild affected contexts
   ↓
terminate offending process if necessary
   ↓
desktop continues
```

The same philosophy applies more broadly: a device failure should be contained at the narrowest practical boundary.
