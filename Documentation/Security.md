# Native security foundation (Step 26 and Era III cleanup)

Every user-mode program may be malicious. Every user-mode service may be fully compromised. A program's name, image format, PID, authorship, and service classification confer no implicit authority.

This is the native authorization contract for the current single-CPU, single-user-thread-per-process kernel. It is an implemented boundary with executable checks, not a claim that zOS is ready for sensitive workloads or has been formally verified.

## Trust and identity

The hardware, firmware handoff, kernel, kernel drivers, and trusted boot provisioning code remain in the trusted computing base. A kernel memory-corruption bug can invalidate these guarantees. Privileged services are trusted only within the resources actually delegated to them; a compromised service can misuse everything in that scope.

| Subject            | Principal         | Process instance           | Privileges                                   |
| ------------------ | ----------------- | -------------------------- | -------------------------------------------- |
| Kernel process     | Kernel:1          | Monotonic kernel object ID | ProvisionInitialCapabilities, ManageServices |
| Native application | Application ID    | Same object ID             | None                                         |
| Native service     | Service ServiceId | Distinct process object ID | None                                         |

Tokens are constructed inside process initialization, stored in private kernel memory, and exposed only through const kernel access. No syscall accepts a token, principal override, privilege assignment, or service identity supplied by userspace. Service launch requires an active kernel authority with ManageServices. A user process can never receive a Kernel token through the isolated-process constructor.

Object IDs never wrap into reusable identities: exhaustion stops object creation. PIDs are informational execution labels, not authorization principals. A restarted service may retain its logical principal while receiving a new process instance. Restart is not implemented in this milestone.

## Grant and use

`Security::AccessCheck` evaluates a fixed-capacity additive allowlist. Rules match an exact principal or an explicitly selected principal kind. Every requested bit must be allowed. Empty descriptors deny every principal, including Kernel. There are no implicit owner grants, null-descriptor exceptions, deny-ACE ordering, inheritance, or maximum-access expansion.

Object descriptors are installed once before capability publication. The first successful handle installation freezes even a default empty descriptor. Rights must belong to that object type; zero and unknown masks fail. Policy checks do not mutate objects, handles, or reference counts. Owner retirement prevents new publication and raw reference acquisition, but does not revoke existing rights. Existing handle acquisitions retain references until operations finish; the final release is allowed only after owner retirement. Closing a handle withdraws the slot before finalization, and a destroyed object cannot be republished.

Two capability-acquisition paths exist:

1. `CapabilityAccess::Open(subject, object, rights, output)` derives identity from the subject process and checks the object's immutable descriptor before installation. Native self-process and self-thread opens use this path.
2. `CapabilityAccess::ProvisionInitial(authority, recipient, object, rights, output)` is explicit root delegation. It requires the kernel provisioning privilege and an active isolated recipient whose initial capabilities are still open. The object does not need a public-open policy. This is the authority by which boot supplies private IPC and test capabilities, not an unlabelled kernel-mode exception inside AccessCheck.

Raw handle insertion is private to CapabilityAccess. Handle use always resolves in the caller's own table, validates type/rights, and retains the object. A narrow handle stays narrow regardless of its holder's token. Zero rights cannot bypass acquisition checks. Closing a handle changes its generation; a slot is permanently retired when its 32-bit generation space is exhausted.

The scheduler seals initial provisioning before first publication of an isolated process's thread. Additional user threads are rejected. The older CR3 integration fixture may execute a trusted kernel trampoline before configuring its user entry; its token is already installed and provisioning is already sealed. No user-controlled kernel entrypoint is exposed.

## Services and IPC

Service definitions carry an immutable client allowlist for ServiceConnect. Register, Start, StartAutomatic, and client brokering require explicit kernel service-management authority. Services inherit neither management nor provisioning privileges.

Each service receives only control-send, request-receive, and reply-send capabilities. Each service owns a distinct bounded control Port. A supervisor poll processes at most eight queues times sixteen messages, so one service cannot consume a peer's READY queue capacity or make one poll unbounded.

The send syscall stamps PID, principal kind, principal ID, and process-instance ID from the current kernel process context. Payload values never authenticate a caller. READY validation requires the correct control queue, logical ServiceId, and stamped execution identity. Kernel callers of Port::Send pass a Process, not an arbitrary sender-number argument.

A service instance has one exclusive client process for its entire lifetime. Client access requires policy authorization and pre-execution provisioning. The two endpoint grants roll back together on failure; binding occurs only after both succeed. Closing handles or exiting does not make the reply queue available to another client. Reconnection, discovery, and multiple clients require isolated connection/reply lifetimes in a later milestone.

The built-in transform/probe service explicitly allows Application principals. This is a deliberate policy for a harmless public probe, not the default for other services. Tests also create a service restricted to exact application principals.

Endpoint closure is a kernel-owner operation, not a new Ring 3 management privilege. A service failure withdraws operational send/receive even for previously delegated handles; those handles retain object identity until their normal close. A failed/cancelled receive leaves the user output unchanged. Explicit service shutdown checks the existing service-management privilege; it does not forcibly terminate a live user context. Closing one service does not revoke another service's endpoints. Connection binding is still one client per service instance; no automatic rebinding is performed.

## Memory, execution, and finite work

User-copy checks canonical ranges, overflow, every page's effective user/write permissions, and physical backing before writing. Translation combines U/S and R/W across all paging levels and NX across any level. Validation and the complete copy share one local critical section; receive revalidates after waking from a blocking wait. Failed prevalidation does not partially overwrite the output.

| Resource                                   | Current bound |
| ------------------------------------------ | ------------: |
| Handles per process                        |            64 |
| Entries per allowlist                      |             8 |
| Registered services                        |             8 |
| Messages per Port                          |            16 |
| Section views per process                  |            64 |
| Total section pages mapped per process     | 4096 (16 MiB) |
| Native static ELF file                     |        32 MiB |
| Native ELF program headers                 |            64 |
| Native ELF load segments                   |             8 |
| Native image pages, summed across segments | 4096 (16 MiB) |
| Native stack pages                         |   256 (1 MiB) |

Section quotas are charged before allocation and released on unmap/exit. ELF work limits are checked before page scans, allocation, and zero-fill. These limits complement W^X mapping rules and checked arithmetic. They are current native limits, not promises about later Linux or Windows ABI limits.

Every context switch eagerly saves/restores the full 512-byte legacy x87/MMX/SSE image, including XMM0–15 and control state. New contexts start from a cleared default image. Kernel C++ remains compiled without floating/SIMD register use. CR0/CR4 are configured explicitly; OSXSAVE, FSGSBASE, protection keys, CET, Key Locker, user interrupts, and user RDPMC permission are disabled because their state/interfaces are not yet owned. AVX and newer XSAVE-managed execution remains unsupported and faults in the process. No lazy FPU ownership is used.

Supported synchronous user exceptions, including divide, debug, stack, alignment, x87, and SIMD exceptions, terminate the process. NMI, double fault, machine check, and kernel-mode exceptions retain system fault handling. Architecture vector/error details are retained in fault records.

## Preemption and owner death

Shared PMM, heap, virtual-allocation, and page-map mutation entrypoints now retain BSP exclusion through each ownership/metadata transaction. Protected structural walks cannot race a scheduled mutator. A protected syscall alone cannot protect a different kernel allocation that was interrupted earlier; the reusable allocator boundary is protected too. These operations do not block or schedule. Nested scopes preserve the original IF state; they are not SMP locks and individual-operation latency still needs attention as workloads grow.

A thread tracks all owned mutexes. Normal exit and contained user faults detach and permanently abandon those mutexes, wake all current waiters without ownership, and make future waits report `ABI::WaitStatus::Abandoned`. `WaitForObjectStatus` distinguishes that outcome; the Boolean wrapper returns false. There is no operation to declare the protected data repaired or make the mutex reusable. A compromised live owner can still deny cooperation within its delegated resources.

Exhausted handle slots remain permanently unusable, but an empty retired slot is valid table state and does not block `CloseAll`. Section page lookup rejects the first invalid index as well as larger values. Regression tests cover these boundaries, multiple owned mutexes, normal/faulted owner death, and late waiters.

## ABI and validation

`QueryProcessSecurity` (native syscall 16) copies a versioned 64-byte, fully initialized snapshot of the current process only. The buffer size must match exactly. Reserved words are zero; there are no kernel pointers, token handles, mutation operations, or cross-process identity-query authority.

Run:

```bash
python3 Tools/VerifyDevEnv.py
python3 Tools/Verify.py --host-only
python3 Tools/Verify.py --tests Full Core
```

The checked-in host suite executes the production access-check code at both optimization levels with sanitizer support. Host tooling tests cover unexpected emulator exits and build/verification contracts. The full boot suite includes allocator preemption stress, section boundaries, safe handle retirement, and mutex abandonment; Core intentionally omits those integration examples. Successful smoke requires a live guest through the deadline as well as milestones and no fatal diagnostic. Ring 3 probes test direct syscalls, forged identity claims, restricted capabilities, invalid buffers, finite resource limits, process cleanup, isolated FP state under timer preemption, hostile service traffic, divide-fault containment, and rejection of unsupported AVX/protection-key instructions.

## Explicit limits

Accounts, passwords, external authentication, impersonation, token duplication, mutable policies, capability revocation, handle transfer, public service discovery, and multi-client brokering are not implemented. Existing handles keep their granted rights for their lifetime. Kernel-selected embedded images remain the executable source; no native user exec/create-process or external ELF/PE loading syscall exists yet.

Service supervision currently records peer death but does not close endpoint lifetimes or complete blocked client receives; cancellation/reconnection remains explicit future work. The example service protocol and failure-injection data are private to that example, not public kernel privileges.

Local interrupt exclusion is a BSP serialization mechanism, not an SMP lock. AP execution and concurrent threads in one user address space must not be enabled before adding ownership-safe synchronization and TLB/user-copy rules. Kernel code, full process/image reclamation, malicious kernel modules, device DMA, hardware errata, speculative side channels, authentication, and future compatibility-layer behavior are not proved secure by these tests. Future compatibility entrypoints must derive caller identity from kernel execution context and use this same grant/use contract.

Design references: [NIST reference monitor](https://csrc.nist.gov/glossary/term/reference_monitor), [Saltzer and Schroeder](https://web.mit.edu/saltzer/www/publications/protection/Basic.html), and [Intel architecture manuals](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html).

The next [module contract](Modules.md) requires bounded parsing/relocation, final memory permissions, owned rollback/publication, and explicit admission for privileged code. Kernel/driver modules expand the trusted computing base; format metadata and claimed privileges cannot authorize themselves. Security gates apply when an attack surface is introduced, regardless of later roadmap hardening milestones.
