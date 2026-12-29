# Architecture

This document describes the native kernel through **Step 26 and the Era III cleanup**. Step 27, native module loading, is next. Filesystems, general device drivers, networking, a desktop, and foreign executable compatibility remain planned work.

## Identity and ownership

zOS is an independent, NT-inspired operating system. Its native process, object, memory, scheduling, and service model is the foundation; later Windows/Linux compatibility translates onto those facilities.

`KernelRuntime` is the permanent ownership root for boot, memory, architecture, platform, time, processes, scheduling, userspace, services, and permanent runtime. It keeps subsystem state alive; ordinary code receives explicit dependencies rather than using it as a service locator. The root is private to kernel entry and bootstrap; the permanent runtime receives its scheduler, timer, memory, kernel process, and service manager directly. Platform owns the ordered PCI enumeration and IOMMU initialization before Boot admits drivers. Files represent concepts and directories represent subsystem ownership. Keep both giant catch-all files and pattern-driven tiny abstractions out of the design.

`Kernel/Support/Types.hpp` defines the kernel integer vocabulary and `Integer.hpp` defines checked arithmetic reused by static ELF, ZDL and driver image loading. Memory owns address, page, span and mapping types; the primitive layer does not depend on memory internals. Boot and public ABI declarations remain separate contracts.

## Boot to runtime

The UEFI loader validates and loads the kernel ELF, prepares a stack and a versioned firmware-independent handoff, obtains the final memory map, and exits boot services. Kernel initialization validates/internalizes that handoff, establishes physical/bootstrap memory, installs AMD64 descriptor/interrupt state, constructs permanent mappings, and switches to a permanent kernel stack.

### Firmware and executable admission (inter-era IV-G)

The firmware entrypoint now coordinates four responsibilities: platform discovery, temporary boot input and package ownership, kernel image ownership, and prepared handoff storage. File and protocol owners close before the final memory map is acquired; kernel and package pages remain live through the nonreturning transfer. Partial handoff preparation releases map, environment and stack pages in reverse order. Before the first `ExitBootServices` call, map growth may resize storage and errors may unwind. After the first call, only the existing map buffer and bounded map-key retries are used; failure halts with debug-port output and never unwinds firmware owners.

`Shared/Executables` defines the ELF64 AMD64 wire layout and bounded header/program-table admission used by firmware, native static executables, ZDLs and SYS drivers. It validates file ranges, alignment and readable W^X load permissions without equating their execution policies. The firmware planner validates all nonempty load pages before reserving a single bounded span; the entry must point into file-backed executable bytes. User and kernel entry points cannot point at executable zero-fill. ZDL dynamic metadata must be backed by a load segment where parsed; ZDL relocation writes and initializers continue to use the module manager's own user-address and permission checks. SYS driver descriptors, relative-relocation policy, kernel mappings and entry invocation remain separately enforced.

The kernel is intentionally still low-linked. Boot protocol v3 passes one identity-mapped entry and the physical image span. A higher-half transition must change the linker and code model together with the physical/virtual load plan, a mapped low entry trampoline, CR3 and stack transition, bootstrap metadata lifetime, and per-process shared mappings; the temporary lower-half supervisor mapping must then be retired. Merely changing the linker base or permitting unequal ELF virtual/physical addresses would jump into an unmapped address. This is not part of IV-G; validate the transition independently with both boot profiles before removing the low mapping.

Platform initialization establishes ACPI/MADT, CPU capabilities, Local APIC, HPET/monotonic time, and timer delivery. The kernel process and BSP scheduler then establish thread/context ownership and preemption. Native syscall entry and user-fault policy are bound before the automatic user-mode service starts. The default full profile runs integrated regressions; both profiles retire the bootstrap thread and enter the permanent runtime. The dedicated idle context is never a member of the ordinary ready queue; when no ordinary thread can run, it checks the queue with interrupts disabled and executes the atomic interrupt-enable/halt sequence. A bounded, BSP-owned deferred-work FIFO accepts nonblocking submissions from maskable interrupts or threads. The permanent worker sleeps on a wait queue when empty, and performs service supervision in thread context, with interrupts enabled. Pending duplicate work coalesces; submitted contexts must remain alive until execution. The permanent worker reclaims the retired bootstrap thread and its borrowed primary stack only after switching to its own stack. Failed service execution resources are reclaimed after supervision has recorded failure.

The loader's unexpected-return fallback executes HLT in a nonreturning loop. It is not a normal kernel shutdown path.

## Memory and BSP serialization

The PMM controls ownership tokens for physical backing, with explicit allocation/release and boot-memory reclamation. Bootstrap metadata is promoted to permanent storage. The heap owns its arena/backing and validates allocations; the virtual allocator owns address reservations separately from physical backing and page mappings.

Every isolated process has an independent page-table root. Upper-half kernel branches are shared; transitional lower-half supervisor mappings reproduce the still-low-linked kernel image. Kernel code/data, user code/data, and stacks have deliberate permissions and unmapped guards. Translation combines U/S and R/W restrictions across all ancestors and NX restrictions at any level. User copies prevalidate the complete range and retain local exclusion through the copy.

Shared PMM/heap/virtual-allocation mutations and page-table construction/mutation use nested local interrupt exclusion at reusable entrypoints. Structural walks that can encounter mutable mappings/metadata are also protected. This prevents an interrupted kernel allocation from being re-entered by a scheduled process. Individual operations release exclusion before the next load/copy phase; an entire executable launch is not one interrupt-disabled transaction. `SwitchTo`/`Activate` retain their explicit IF-clear precondition.

This is a **BSP serialization contract**, not SMP synchronization. Allocation paths do not block or schedule while they hold exclusion. Heap, reservation metadata, page tables, and PMM call into one another; SMP work must design their ownership and lock ordering before replacing these scopes with locks. Time spent scanning or copying inside an individual allocator still affects interrupt latency. A future allocator redesign may shorten it without weakening atomicity.

Sections own zeroed backing pages and a maximum protection set. Per-process views retain section references, reserve their own addresses, and enforce 64-view/4096-page limits. A view created through an existing authorized handle clones the acquired reference even after owner retirement. Final section destruction releases its physical backing and heap metadata only after mappings are gone. A rollback failure that may retain live PTEs is fatal rather than allowing backing to be freed. Existing static images and stacks use a separate fixed-image layout; future modules must coordinate all reservations and guards rather than assume those ranges never overlap. COW, demand paging, mapped files, and a general anonymous user allocator are not implemented.

## Execution and scheduling

A process has a PID, immutable security token, lifecycle state, address space, handle table, view collection, thread membership, and exit/fault records. PID 0 borrows the active kernel map. User processes own isolated maps and currently permit one user thread each.

Thread states are `Ready`, `Running`, `Blocked`, and `Terminated`. A thread owns or borrows a kernel stack, carries saved CPU state, and belongs to one process. The BSP scheduler maintains a round-robin ready queue. Wait queues detach blocked threads from runnable rotation and requeue them on wake. Context switches update CR3, TSS RSP0, processor-local current ownership, and the syscall entry stack.

Every switch eagerly preserves legacy x87/MMX/SSE state. Unsupported XSAVE-managed/user-visible state features remain disabled. There is no lazy FP owner. The kernel is compiled without FP/SIMD register use.

Termination is distinct from reclamation. A terminated thread cannot resume, process views and handles close, and owned mutexes are abandoned before the thread leaves execution. IV-E gives the instance owner an explicit post-exit reclamation boundary, allowing inspection of exit/fault records and user memory before teardown. Prepared but unpublished instances can also be discarded. The owner first detaches the retired thread and releases its stack, then withdraws ZDL/bootstrap and executable/stack translations before releasing their physical backing, destroys the now-empty per-process reservation allocators, and releases the private CR3 root and its owned page-table metadata. Launch failures unwind acquired resources in reverse ownership order.

Kernel upper-half branches are shared, not owned by each process. While private roots reference them, existing top-level branches are preserved and new upper-half branches may not be introduced; lower levels of mapped kernel arenas remain mutable. No private root may be destroyed while active or while user leaf mappings remain. Shared section and module reservation arenas remain separate and nonoverlapping. The current contracts are BSP-only and the process launcher remains single-threaded; dynamic module unloading and arbitrary process creation are not introduced here.

## Objects, capabilities, and synchronization

Objects have nonreusable monotonic IDs, explicit types, one initial owner reference, immutable published security descriptors, and type-specific valid rights. A reclaimable object follows Owned → Published (if a handle is installed) → Closing → Destroying → Destroyed. The storage owner explicitly releases its reference with `ReleaseOwner`; closing withdraws new handle publication and raw-reference acquisition, not existing capability rights. A live handle or strong reference can still be used or cloned. After the final reference drains, the registered type-specific finalizer runs exactly once, with local interrupts masked. It tears down resources but does not free the object storage; the owner must keep that storage valid until Destroyed and no access may occur after storage reuse. Reinitializing a destroyed identity is rejected. Process and thread owners enable final reference release only after execution resources have been detached; query references can retain identity and exit/fault state, not live memory or a stack. Drivers and devices still retain permanent owner references. Blocking wait/receive operations, armed timer-list membership, and mutex ownership links hold strong references. Their release follows unlink/handoff or resumption, never precedes it. Queued IPC messages contain values rather than referenced object pointers. A process handle combines slot and generation. Resolution validates the calling process's table, type, and rights and retains a temporary object reference, including while closing. Handles are invalidated before their references are released; close-all accounts for same-object aliases. Exhausted generations retire slots permanently; empty retired slots remain valid table state and do not prevent cleanup.

User identities and services confer no implicit authority. Checked opens use the target object's policy; privileged initial delegation is explicit and closes before first scheduling. See [Security](Security.md) for the full grant/use contract.

Events, semaphores, mutexes, and timers support blocking waits. Mutexes also belong to intrusive per-thread ownership lists. On normal owner exit or contained user fault, all its owned mutexes become permanently abandoned, their waiters wake without receiving ownership, and future waits report abandonment immediately. There is no recovery/reset operation yet: protected data may have been left inconsistent.

IV-F separates operational closure from owner release. The local scheduler can cancel a still-queued wait; unlinking, publishing the Ready thread, and recording its single completion are one interrupt-masked transaction. A committed satisfaction is not revoked retroactively. Events and semaphores can close and discard signaled state/tokens. A closed mutex rejects new waits and wakes blocked waiters without ownership; its existing owner may still release it, or termination abandons the owner link. Timer cancel clears the deadline and completes current waiters as Cancelled; close also withdraws the armed-list reference and rejects future arms. Callers must close explicitly before releasing the owner when they need cancellation. Outstanding handles or operation pins keep storage alive through resumption. The wait ABI distinguishes Satisfied, Abandoned, Cancelled, Closed, and Failed; its bool wrapper succeeds only for Satisfied.

`WaitForObjectStatus` exposes `Satisfied`, `Abandoned`, and `Failed`; the Boolean convenience wrapper is true only for `Satisfied`. This preserves existing successful callers while making owner death distinguishable.

## Native userspace and ABI

AMD64 syscall entry uses a kernel-owned stack and never dereferences the untrusted user stack. Native numbers/results use RAX; arguments use RDI, RSI, RDX, R10, R8, R9. RCX/R11 are architectural clobbers. Entry validation, architectural return-state sanitization, native dispatch, and subsystem implementations are separate responsibilities.

The current 17 calls are defined in [ABI/SystemCalls.hpp](../ABI/SystemCalls.hpp):

| Calls | Responsibility |
| --- | --- |
| `GetProcessId`, `ExitProcess` | Current identity label and normal termination |
| `OpenCurrentProcess`, `OpenCurrentThread`, `CloseHandle` | Checked self-capabilities and closure |
| `GetProcessIdFromHandle`, `GetThreadIdFromHandle` | Typed identity queries |
| `WaitForObject`, `SignalEvent`, `ResetEvent`, `ReleaseSemaphore`, `ReleaseMutex` | Blocking synchronization |
| `MapSection`, `UnmapView` | Capability-limited section views |
| `SendMessage`, `ReceiveMessage` | Bounded native IPC |
| `QueryProcessSecurity` | Versioned current-process identity snapshot |

The static ELF loader validates bounded file/header/segment/image/stack work, rejects W+X and dynamic/interpreted images, initializes backing, maps permissions, and constructs the guarded stack. `UserProcessInstance` follows Prepare → initial capability/bootstrap provisioning → Start; scheduler publication seals initial provisioning. Kernel-selected embedded images remain the executable source. The user runtime supplies native startup, constructors, termination callbacks/destructors, memory functions, and syscall wrappers; it is not a full libc or standard library.

## IPC and services

Ports hold bounded fixed-size message queues and receive waiters. The kernel stamps sender PID, principal, and process-instance identity from actual execution context. Payload claims never authenticate the sender.

The service manager requires kernel management authority to register/start/broker services. Each service has its own bounded supervisor port plus private request/reply ports. READY validation checks queue provenance and stamped identity. Poll work is bounded. An immutable service client policy and pre-execution delegation authorize exactly one client process for the service instance's lifetime.

The built-in `SystemService` is a deliberately public transform/probe example, not a privileged catch-all. Its example messages and failure-injection startup value live in `User/Services/SystemService/Contract.hpp`; general service bootstrap data remains in `ABI/Services.hpp`. Program-specific `StartupData` is opaque to the kernel and grants no authority.

Port close is abortive: no additional messages are accepted, queued value messages are discarded, and blocked receivers complete as Closed. Cancelling a single receive does not consume a queued message. Send/receive expose typed Success, Closed, Cancelled, and Failed statuses; bool wrappers preserve success-only behavior. A failed receive does not copy a message into userspace. Port owner retirement is separate; a retained handle observes the closed endpoint until its last reference drains.

Preparation remains unpublished until scheduler admission, so supervision cannot mistake an uninitialized record for a terminated process. Service supervision drains READY messages before observing termination, records exit/fault evidence, closes all three service endpoints, and releases their owners. A peer blocked on the reply endpoint therefore wakes even if no response can be produced. Kernel management authority can request cooperative shutdown of a running service (Running → Stopping → Stopped on clean exit, or Failed on fault/nonzero exit), or stop a registered but unstarted service. The built-in service treats closed endpoints as a clean exit. Terminal records and identities remain available; process reclamation occurs after inspection. The exclusive client binding is not silently recycled if a client exits; a live server can remain idle while awaiting work. Restart, discovery, reconnection, multi-client isolation, arbitrary process termination, and enforced shutdown deadlines for uncooperative services remain future work.

## Tests and profiles

`Tests=Full` is the default in both Debug and Release. Integration cases and their private `constinit` fixtures live together under `Kernel/Tests/Integration/`; no separate `Fixtures/` directory is required. Tests retain objects that scheduler/diagnostic references may still need.

`Tests=Core` omits integration translation units and historical user regression images. It retains the automatic system service and foundational boot/memory/object/scheduler verification. It is not a claim of a production kernel or generalized process management. See [Development](Development.md) for the exact acceptance matrix.

## Next boundaries

The [module contract](Modules.md) defines Step 27 entry conditions: bounded parsing, coordinated reservations, relocation/final permissions, explicit ABI/version ownership, transactional publication/rollback, and privileged-code admission. Kernel drivers expand the trusted computing base; a module's own metadata cannot authorize that expansion.

Hardware consumers will use versioned native capabilities rather than vendor downcasts. See [Driver and I/O Direction](DriverAndIO.md). Foreign executable adapters will use the same native process/object/security machinery; see [Compatibility](Compatibility.md).
