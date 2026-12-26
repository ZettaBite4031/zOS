# Native module loading: Step 27 contract

This is the design gate for Step 27. An initial native ZDL loader is now present in the working tree, including embedded modules, preparation-time linking, and integration probes. It has not yet passed the required boot acceptance matrix. The privileged driver ABI remains future work.

## Authority and identity

A module identity, filename, executable format, service label, or self-declared privilege requirement cannot grant authority. The kernel selects which process may load which module kind and what resources it may obtain. Compatibility aliases resolve to native contracts without creating separate foreign process/object/security implementations.

User modules execute with their process's existing token and delegated capabilities. They do not acquire the kernel's provisioning privilege. Kernel/driver modules are a separate privileged kind and become part of the trusted computing base. Their admission policy must exist before privileged execution is added in Step 28; development trust policy must be explicit. Authentication/signing cannot be postponed merely because broader hardening has a later roadmap number.

## Owned transaction

The loader needs an explicit state/ownership record for parsing, reservation/backing acquisition, import resolution, relocation, final permissions, initialization, and publication. Reject invalid inputs and resource limits before expensive work or side effects. Publish usable exports only when the committed state is coherent.

Every failure before publication must unwind acquired references, reservations, mappings, and backing in reverse dependency order. Test allocation/resolve/relocate/initialization failures at each boundary. Retained diagnostic records must not retain unbounded failed-image resources. Existing static ELF rollback and a process launch's `Failed` state are useful pieces; neither is an end-to-end module transaction.

Initialization callbacks can have external effects. Define their execution privilege and commit point; rollback of kernel-owned resources cannot promise to undo arbitrary application/service side effects. Failed user initialization follows the process containment contract. A kernel module is trusted code, so its memory corruption or arbitrary fault cannot be treated as a safely contained user failure.

## Bounded input and dependency work

Before implementing a format, specify the supported file/ABI/machine/relocation subset. Check file ranges, addition/multiplication, alignments, target ranges, symbol/string-table bounds, relocation widths/addends, and duplicate/overlapping regions before reading or writing. Unknown relocation/metadata requirements fail explicitly.

Bound file bytes, image pages, module count, total dependency depth/count, symbol/string data, relocation count, and initialization work. Include aggregate per-process/module-graph charges; the current section-view quota is not automatically a module quota. Detect cycles and version conflicts deterministically. Never resolve a failed dependency by silently loading an unrelated implementation.

## Mapping and publication

Coordinate image, stack, section, module, and guard reservations in one process address-space ownership story. Current fixed static-image mappings and `UserMappings`' dynamic reservation span are separate mechanisms; a module loader cannot assume convention alone prevents overlap.

Construct/relocate through controlled kernel-owned access, then establish final RX/RO/RW permissions before executing or publishing code. Avoid persistent writable executable pages and writable aliases of published executable storage. Define how permission changes and shared kernel branches become visible, how references pin mappings, and which TLB invalidations are required. The BSP exclusion scopes do not solve future SMP publication/shootdown rules.

## ABI and lifecycle

Define image/module metadata version, required features, import/export naming, symbol visibility, dependency/version selection, and initialization order. Version the public module/driver contract deliberately; do not expose private C++ object layout or allocator implementation merely because the first implementation can link it.

Every returned interface/export/reference needs an owner and release rule. Specify allocation/free ownership across module boundaries. Unload requires proof that callbacks, threads, mappings, handles, interfaces, and dependent modules cannot execute or dereference the image. Omitting unload initially is acceptable only as an explicit bounded lifetime policy; pretending a reference count alone proves safe unload is not.

General process reaping, SMP, public user exec/load syscalls, TLS/dynamic runtime support, service reconnection, and multi-client brokering remain separate work unless the milestone explicitly takes them on. Preserve the native capability boundary for every future Windows/Linux loader or syscall adapter.

## Observable completion

Step 27 needs a documented supported module subset, an actual import/export/relocation path, bounded dependency/version handling, final permission checks, and reproducible negative/rollback tests. Debug and Release Full regressions must continue to pass. The milestone must identify the source and authority of its module bytes and clearly distinguish reusable loader mechanisms from the later privileged driver ABI.
