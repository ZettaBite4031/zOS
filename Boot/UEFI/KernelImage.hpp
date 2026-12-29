#pragma once

#include <Boot/UEFI/TextWriter.hpp>
#include <Boot/UEFI/KernelLoadPlan.hpp>

namespace Zos::Boot {
    class KernelImage final {
    public:
        KernelImage(UEFI::BootServices& services, TextWriter& output) noexcept
            : m_BootServices(&services), m_Output(output) {}
        ~KernelImage() {
            if (m_KernelPagesAllocated) {
                const auto status = m_BootServices->FreePages(m_LoadedKernelBase, m_LoadedKernelPageCount);
                if (UEFI::IsError(status)) m_Output.ReportFailure("release kernel allocation", status);
            }
        }
        KernelImage(const KernelImage&) = delete;
        KernelImage& operator=(const KernelImage&) = delete;

        Uint64 Entry() const noexcept { return m_EntryPoint; }
        PhysicalRange Range() const noexcept { return {m_LoadedKernelBase, m_LoadedKernelSize}; }

        UEFI::Status Load(const void* data, Uint64 size) noexcept {
            using namespace ExecutableFormat;
            if (m_KernelPagesAllocated) return UEFI::InvalidParameter;
            KernelLoadPlan plan;
            if (const char* error = plan.Build(data, size)) return m_Output.ReportValidationFailure(error);
            const auto* header = plan.Image.FileHeader;
            const auto* program_headers = plan.Image.Programs;
            const auto* image_bytes = static_cast<const Uint8*>(data);
            m_EntryPoint = plan.Entry;
            m_Output.Write("[zOS/Boot] Kernel size: ");
            m_Output.WriteDecimal(size);
            m_Output.WriteLine(" bytes");
            m_Output.Write("[zOS/Boot] Entry point: ");
            m_Output.WriteHex(plan.Entry);
            m_Output.WriteLine("");
            m_Output.Write("[zOS/Boot] Load segments: ");
            m_Output.WriteDecimal(plan.LoadCount);
            m_Output.WriteLine("");
            m_Output.WriteLine("[zOS/Boot] ELF64 AMD64 executable verified");
            m_Output.WriteLine("[zOS/Boot] Kernel image validation complete");

            UEFI::PhysicalAddress allocation_address = plan.Allocation.Base;
            UEFI::Status status = m_BootServices->AllocatePages(UEFI::AllocateType::Address, UEFI::MemoryType::LoaderData, (plan.Allocation.Size / BootPageSize), &allocation_address);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("allocate the kernel's physical memory span", status);

            m_LoadedKernelBase = allocation_address;
            m_LoadedKernelSize = plan.Allocation.Size;
            m_LoadedKernelPageCount = (plan.Allocation.Size / BootPageSize);
            m_KernelPagesAllocated = true;

            if (allocation_address != plan.Allocation.Base)
                return m_Output.ReportValidationFailure("Firmware returned an unexpected address for an exact kernel allocation");

            auto* allocation = reinterpret_cast<void*>(static_cast<UEFI::UintN>(m_LoadedKernelBase));
            m_BootServices->SetMem(allocation, m_LoadedKernelSize, 0);

            UEFI::UintN loaded_segment_index = 0;
            for (UEFI::UintN i = 0; i < header->ProgramHeaderCount; i++) {
                const ProgramHeader& segment = program_headers[i];
                if (segment.Type != ProgramType::Load || segment.MemorySize == 0) continue;
                if (segment.FileSize != 0) {
                    auto* destination = reinterpret_cast<void*>(static_cast<UEFI::UintN>(segment.PhysicalAddress));
                    const void* source = image_bytes + segment.Offset;
                    m_BootServices->CopyMem(destination, source, segment.FileSize);
                }

                m_Output.Write("[zOS/Boot] Loaded segment ");
                m_Output.WriteDecimal(loaded_segment_index);
                m_Output.Write(" at ");
                m_Output.WriteHex(segment.PhysicalAddress);
                m_Output.WriteLine("");
                loaded_segment_index++;
            }

            status = VerifyLoadedKernel(plan, image_bytes);
            if (UEFI::IsError(status)) return status;

            m_Output.Write("[zOS/Boot] Kernel allocation base: ");
            m_Output.WriteHex(m_LoadedKernelBase);
            m_Output.WriteLine("");

            m_Output.Write("[zOS/Boot] Kernel allocation size: ");
            m_Output.WriteDecimal(m_LoadedKernelSize);
            m_Output.WriteLine(" bytes");

            m_Output.WriteLine("[zOS/Boot] Kernel segments loaded and verified.");

            return UEFI::Success;
        }

    private:
        UEFI::Status VerifyLoadedKernel(const KernelLoadPlan& plan, const Uint8* imageBytes) noexcept {
            using namespace ExecutableFormat;

            const auto* header = plan.Image.FileHeader;
            const auto* programHeaders = plan.Image.Programs;

            const UEFI::Uint64 allocationEnd = m_LoadedKernelBase + m_LoadedKernelSize;
            if (allocationEnd < m_LoadedKernelBase)
                return m_Output.ReportLoadFailure("loaded kernel allocation range overflows");

            if (m_EntryPoint < m_LoadedKernelBase || m_EntryPoint >= allocationEnd)
                return m_Output.ReportLoadFailure("kernel entry point lies outside the loaded allocation");

            for (UEFI::UintN index = 0; index < header->ProgramHeaderCount; ++index) {
                const ProgramHeader& segment = programHeaders[index];

                if (segment.Type != ProgramType::Load || segment.MemorySize == 0)
                    continue;

                if (segment.PhysicalAddress < m_LoadedKernelBase ||
                    !ContainsRange(
                        segment.PhysicalAddress - m_LoadedKernelBase,
                        segment.MemorySize,
                        m_LoadedKernelSize)) {
                    return m_Output.ReportLoadFailure("a loaded segment lies outside the kernel allocation");
                }

                const auto* source = imageBytes + segment.Offset;
                const auto* destination = reinterpret_cast<const UEFI::Uint8*>(
                    static_cast<UEFI::UintN>(segment.PhysicalAddress)
                );

                for (UEFI::Uint64 byte = 0; byte < segment.FileSize; ++byte) {
                    if (destination[byte] != source[byte])
                        return m_Output.ReportLoadFailure("a loaded segment differs from its ELF file data");
                }

                for (UEFI::Uint64 byte = segment.FileSize; byte < segment.MemorySize; ++byte) {
                    if (destination[byte] != 0)
                        return m_Output.ReportLoadFailure("a loaded segment's zero-fill region is not zero");
                }
            }

            return UEFI::Success;
        }

        UEFI::BootServices* m_BootServices;
        TextWriter& m_Output;
        Uint64 m_EntryPoint{};
        UEFI::PhysicalAddress m_LoadedKernelBase{};
        Uint64 m_LoadedKernelSize{};
        UEFI::UintN m_LoadedKernelPageCount{};
        bool m_KernelPagesAllocated{};
    };
}
