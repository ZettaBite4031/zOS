#pragma once

#include <Boot/UEFI/TextWriter.hpp>
#include <Boot/UEFI/KernelLoadPlan.hpp>

namespace Zos::Boot {
    extern "C" [[noreturn]] void TransferControl(UEFI::PhysicalAddress entryPoint, UEFI::PhysicalAddress stackTop,
        const BootEnvironment* environment) noexcept;

    // Owns handoff storage until the first ExitBootServices attempt.
    // Beyond that point there is no returning/destructing firmware owner.
    class PreparedHandoff final {
    public:
        PreparedHandoff(UEFI::BootServices& services, UEFI::Handle image, TextWriter& output,
            Uint64 entry, PhysicalRange kernel, Uint64 acpi, PhysicalRange package, Uint64 package_size) noexcept
            : m_BootServices(&services), m_ImageHandle(image), m_Output(output), m_EntryPoint(entry),
              m_KernelRange(kernel), m_BootModuleStorage(package), m_BootModulePackageSize(package_size), m_AcpiRsdp(acpi) {}
        ~PreparedHandoff() {
            if (m_ExitAttempted) return;
            const auto release = [&](bool owned, Uint64 base, Uint64 pages) noexcept {
                if (!owned) return;
                const auto status = m_BootServices->FreePages(base, pages);
                if (UEFI::IsError(status)) m_Output.ReportFailure("release handoff storage", status);
            };
            release(m_MemoryMapAllocated, m_MemoryMapBase, m_MemoryMapPageCount);
            release(m_BootEnvironmentAllocated, m_BootEnvironmentBase, m_BootEnvironmentPageCount);
            release(m_KernelStackAllocated, m_KernelStackBase, m_KernelStackPageCount);
        }
        PreparedHandoff(const PreparedHandoff&) = delete;
        PreparedHandoff& operator=(const PreparedHandoff&) = delete;

    private:
        static constexpr Uint64 PageSize = BootPageSize;
        static constexpr UEFI::UintN KernelStackPageCount = 16;
        static constexpr UEFI::UintN MemoryMapSlackDescriptorCount = 64;
        static constexpr UEFI::UintN ExitBootServicesAttemptCount = 4;
        static constexpr Uint64 MaximumAddress = ~Uint64{0};

        static bool TryAlignUpToPage(UEFI::Uint64 value, UEFI::Uint64& aligned) noexcept {
            if (value > MaximumAddress - (PageSize - 1)) return false;
            aligned = (value + PageSize - 1) & ~(PageSize - 1);
            return true;
        }

        UEFI::Status AllocateKernelStack() noexcept {
            UEFI::PhysicalAddress stack_base = 0;
            const UEFI::Status status = m_BootServices->AllocatePages(UEFI::AllocateType::AnyPages, UEFI::MemoryType::LoaderData, KernelStackPageCount, &stack_base);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("allocate the kernel stack", status);

            m_KernelStackBase = stack_base;
            m_KernelStackPageCount = KernelStackPageCount;
            m_KernelStackAllocated = true;

            const UEFI::Uint64 stack_size = KernelStackPageCount * PageSize;
            if (stack_base == 0 || stack_base % PageSize != 0 || stack_base > MaximumAddress - stack_size)
                return m_Output.ReportFailure("validate kernel stack range", UEFI::LoadError);

            m_KernelStackSize = stack_size;
            m_KernelStackTop = stack_base + stack_size;

            m_BootServices->SetMem(reinterpret_cast<void*>(static_cast<UEFI::UintN>(stack_base)), stack_size, 0);

            return UEFI::Success;
        }

        UEFI::Status AllocateBootEnvironment() noexcept {
            UEFI::PhysicalAddress environment_base = 0;
            const UEFI::Status status = m_BootServices->AllocatePages(UEFI::AllocateType::AnyPages, UEFI::MemoryType::LoaderData, 1, &environment_base);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("allocate the boot environment", status);

            m_BootEnvironmentBase = environment_base;
            m_BootEnvironmentPageCount = 1;
            m_BootEnvironmentAllocated = true;
            if (environment_base == 0 || environment_base % PageSize != 0 || environment_base > MaximumAddress - PageSize) return UEFI::LoadError;
            m_BootEnvironment = reinterpret_cast<BootEnvironment*>(static_cast<UEFI::UintN>(environment_base));

            m_BootServices->SetMem(m_BootEnvironment, PageSize, 0);
            return UEFI::Success;
        }

        UEFI::Status ResizeMemoryMapStorage(UEFI::UintN required_size, UEFI::UintN descriptor_size) noexcept {
            if (descriptor_size == 0)
                descriptor_size = sizeof(UEFI::MemoryDescriptor);

            if (descriptor_size > MaximumAddress / MemoryMapSlackDescriptorCount)
                return m_Output.ReportFailure("calculate memory map slack", UEFI::OutOfResources);

            const UEFI::Uint64 slack = static_cast<UEFI::Uint64>(descriptor_size) * MemoryMapSlackDescriptorCount;
            if (required_size > MaximumAddress - slack)
                return m_Output.ReportFailure("calculate memory map storage size", UEFI::OutOfResources);

            UEFI::Uint64 requested_size = required_size + slack;
            UEFI::Uint64 aligned_size = 0;
            if (!TryAlignUpToPage(requested_size, aligned_size))
                return m_Output.ReportFailure("page-align memory map storage", UEFI::OutOfResources);

            const UEFI::UintN page_count = aligned_size / PageSize;
            if (page_count == 0 || aligned_size > 16ULL * 1024 * 1024)
                return m_Output.ReportFailure("calculate memory map page count", UEFI::OutOfResources);

            if (m_MemoryMapAllocated) {
                const UEFI::Status release_status = m_BootServices->FreePages(m_MemoryMapBase, m_MemoryMapPageCount);
                if (UEFI::IsError(release_status))
                    return m_Output.ReportFailure("resize the UEFI memory map storage", release_status);

                m_MemoryMapAllocated = false;
                m_MemoryMapBase = 0;
                m_MemoryMapPageCount = 0;
                m_MemoryMapCapacity = 0;
            }

            UEFI::PhysicalAddress map_base = 0;
            const UEFI::Status allocate_status = m_BootServices->AllocatePages(UEFI::AllocateType::AnyPages, UEFI::MemoryType::LoaderData, page_count, &map_base);
            if (UEFI::IsError(allocate_status))
                return m_Output.ReportFailure("allocate UEFI memory map storage", allocate_status);

            m_MemoryMapBase = map_base;
            m_MemoryMapPageCount = page_count;
            m_MemoryMapCapacity = page_count * PageSize;
            m_MemoryMapAllocated = true;

            if (map_base == 0 || map_base % PageSize != 0 || map_base > MaximumAddress - m_MemoryMapCapacity) return UEFI::LoadError;
            if (m_BootEnvironment != nullptr) {
                m_BootEnvironment->MemoryMapStorage.Base = m_MemoryMapBase;
                m_BootEnvironment->MemoryMapStorage.Size = m_MemoryMapCapacity;
            }

            return UEFI::Success;
        }

        UEFI::Status PrepareMemoryMapStorage() noexcept {
            UEFI::UintN required_size = 0;
            UEFI::UintN map_key = 0;
            UEFI::UintN descriptor_size = 0;
            UEFI::Uint32 descriptor_version = 0;

            const UEFI::Status status = m_BootServices->GetMemoryMap(&required_size, nullptr, &map_key, &descriptor_size, &descriptor_version);
            if (status != UEFI::BufferTooSmall) {
                const UEFI::Status failure_status = UEFI::IsError(status) ? status : UEFI::LoadError;
                return m_Output.ReportFailure("query the UEFI memory map size", failure_status);
            }

            if (descriptor_size < sizeof(UEFI::MemoryDescriptor))
                return m_Output.ReportFailure("validate the UEFI memory descriptor size", UEFI::Unsupported);

            return ResizeMemoryMapStorage(required_size, descriptor_size);
        }

        void PopulateBootEnvironment() noexcept {
            m_BootEnvironment->Signature = EnvironmentSignature;
            m_BootEnvironment->Version = ProtocolVersion;
            m_BootEnvironment->Size = sizeof(BootEnvironment);
            m_BootEnvironment->KernelEntryPoint = m_EntryPoint;
            m_BootEnvironment->KernelImage.Base = m_KernelRange.Base;
            m_BootEnvironment->KernelImage.Size = m_KernelRange.Size;
            m_BootEnvironment->KernelStack.Base = m_KernelStackBase;
            m_BootEnvironment->KernelStack.Size = m_KernelStackSize;
            m_BootEnvironment->EnvironmentStorage.Base = m_BootEnvironmentBase;
            m_BootEnvironment->EnvironmentStorage.Size = PageSize;
            m_BootEnvironment->MemoryMapStorage.Base = m_MemoryMapBase;
            m_BootEnvironment->MemoryMapStorage.Size = m_MemoryMapCapacity;
            m_BootEnvironment->AcpiRsdp = m_AcpiRsdp;
            m_BootEnvironment->BootModuleStorage = m_BootModuleStorage;
            m_BootEnvironment->BootModulePackageSize = m_BootModulePackageSize;
        }

    public:
        UEFI::Status PrepareHandoff() noexcept {
            if (m_PrepareStarted) return UEFI::InvalidParameter;
            m_PrepareStarted = true;
            UEFI::Status status = AllocateKernelStack();
            if (UEFI::IsError(status)) return status;

            status = AllocateBootEnvironment();
            if (UEFI::IsError(status)) return status;

            status = PrepareMemoryMapStorage();
            if (UEFI::IsError(status)) return status;

            PopulateBootEnvironment();
            m_Prepared = true;

            m_Output.Write("[zOS/Boot] Kernel stack: ");
            m_Output.WriteHex(m_KernelStackBase);
            m_Output.Write(" - ");
            m_Output.WriteHex(m_KernelStackTop);
            m_Output.WriteLine("");

            m_Output.Write("[zOS/Boot] Boot environment: ");
            m_Output.WriteHex(m_BootEnvironmentBase);
            m_Output.WriteLine("");

            m_Output.Write("[zOS/Boot] Memory map capacity: ");
            m_Output.WriteDecimal(m_MemoryMapCapacity);
            m_Output.WriteLine(" bytes");

            return UEFI::Success;
        }

    private:
        UEFI::Status AcquireFinalMemoryMap(bool allow_resize) noexcept {
            for (UEFI::UintN attempt = 0; attempt < 4; ++attempt) {
                UEFI::UintN memory_map_size = m_MemoryMapCapacity;
                UEFI::UintN map_key = 0;
                UEFI::UintN descriptor_size = 0;
                UEFI::Uint32 descriptor_version = 0;

                const UEFI::Status status = m_BootServices->GetMemoryMap(&memory_map_size, reinterpret_cast<UEFI::MemoryDescriptor*>(static_cast<UEFI::UintN>(m_MemoryMapBase)), &map_key, &descriptor_size, &descriptor_version);
                if (status == UEFI::BufferTooSmall && allow_resize) {
                    const UEFI::Status resize_status = ResizeMemoryMapStorage(memory_map_size, descriptor_size);
                    if (UEFI::IsError(resize_status)) return resize_status;
                    continue;
                }

                if (UEFI::IsError(status)) return status;

                if (memory_map_size == 0 || memory_map_size > m_MemoryMapCapacity ||
                    descriptor_size < sizeof(UEFI::MemoryDescriptor) ||
                    (memory_map_size % descriptor_size) != 0) {
                    return UEFI::LoadError;
                }

                m_MemoryMapKey = map_key;

                m_BootEnvironment->MemoryMapStorage.Base = m_MemoryMapBase;
                m_BootEnvironment->MemoryMapStorage.Size = m_MemoryMapCapacity;
                m_BootEnvironment->MemoryMapSize = memory_map_size;
                m_BootEnvironment->MemoryMapDescriptorSize = descriptor_size;
                m_BootEnvironment->MemoryDescriptorVersion = descriptor_version;
                return UEFI::Success;
            }
            return UEFI::BufferTooSmall;
        }

        [[noreturn]] void FatalHandoffFailure(const char* operation, UEFI::Status status) noexcept {
            m_Output.Write("[zOS/Boot] FATAL: Failed to ");
            m_Output.Write(operation);
            m_Output.Write(" (status ");
            m_Output.WriteHex(status);
            m_Output.WriteLine(").");

            for (;;) {
                __asm__ volatile("cli; hlt");
            }
        }

    public:
        UEFI::Status CompleteHandoff() noexcept {
            if (!m_Prepared || m_ExitAttempted) return UEFI::InvalidParameter;
            m_Output.WriteLine("[zOS/Boot] Acquiring final UEFI memory map.");
            m_Output.WriteLine("[zOS/Boot] Firmware console disabled for final handoff.");
            m_Output.DisableConsole();

            for (UEFI::UintN attempt = 0; attempt < ExitBootServicesAttemptCount; attempt++) {
                const UEFI::Status map_status = AcquireFinalMemoryMap(!m_ExitAttempted);
                if (UEFI::IsError(map_status)) {
                    if (!m_ExitAttempted) return m_Output.ReportFailure("acquire final UEFI memory map", map_status);
                    FatalHandoffFailure("acquire the final UEFI memory map", map_status);
                }

                m_ExitAttempted = true;
                const UEFI::Status exit_status = m_BootServices->ExitBootServices(m_ImageHandle, m_MemoryMapKey);
                if (exit_status == UEFI::Success) {
                    m_Output.WriteLine("[zOS/Boot] UEFI boot services exited.");
                    m_Output.WriteLine("[zOS/Boot] Entering kernel.");

                    TransferControl(m_EntryPoint, m_KernelStackTop, m_BootEnvironment);
                }

                if (exit_status != UEFI::InvalidParameter)
                    FatalHandoffFailure("exit UEFI boot services", exit_status);

                m_Output.WriteLine("[zOS/Boot] Memory map changed; retrying ExitBootServices.");
            }

            FatalHandoffFailure("exit UEFI boot services after retries", UEFI::InvalidParameter);
        }

    private:
        UEFI::BootServices* m_BootServices;
        UEFI::Handle m_ImageHandle;
        TextWriter& m_Output;
        Uint64 m_EntryPoint;
        PhysicalRange m_KernelRange;
        UEFI::PhysicalAddress m_KernelStackBase{};
        UEFI::PhysicalAddress m_KernelStackTop{};
        UEFI::Uint64 m_KernelStackSize{};
        UEFI::UintN m_KernelStackPageCount{};

        PhysicalRange m_BootModuleStorage{};
        Uint64 m_BootModulePackageSize{};

        UEFI::PhysicalAddress m_BootEnvironmentBase{};
        UEFI::UintN m_BootEnvironmentPageCount{};
        BootEnvironment* m_BootEnvironment{};

        UEFI::PhysicalAddress m_MemoryMapBase{};
        UEFI::UintN m_MemoryMapPageCount{};
        UEFI::UintN m_MemoryMapCapacity{};
        UEFI::UintN m_MemoryMapKey{};
        UEFI::UintN m_AcpiRsdp{};

        bool m_PrepareStarted{};
        bool m_Prepared{};
        bool m_ExitAttempted{};
        bool m_MemoryMapAllocated{};
        bool m_BootEnvironmentAllocated{};
        bool m_KernelStackAllocated{};
    };
}
