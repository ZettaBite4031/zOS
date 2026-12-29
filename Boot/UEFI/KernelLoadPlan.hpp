#pragma once

#include <Shared/Executables/ImageView.hpp>
#include <Boot/Protocol.hpp>

namespace Zos::Boot {
    inline constexpr Uint64 KernelImageMaximumBytes = 64ULL * 1024 * 1024;
    inline constexpr Uint64 BootPageSize = 4096;

    // Protocol v3 enters the kernel under firmware's identity mapping.
    // A distinct virtual entry requires a different transition contract.
    struct KernelLoadPlan final {
        ExecutableFormat::ImageView Image{};
        PhysicalRange Allocation{};
        Uint64 Entry{};
        Uint64 LoadCount{};

        [[nodiscard]] const char* Build(const void* bytes, Uint64 size) noexcept {
            using namespace ExecutableFormat;
            Image.FileHeader = nullptr;
            Image.Programs = nullptr;
            Allocation.Base = 0;
            Allocation.Size = 0;
            Entry = 0;
            LoadCount = 0;
            ExecutableFormat::ImageView parsed;
            Uint64 load_count = 0;
            if (size > KernelImageMaximumBytes ||
                parsed.Initialize(bytes, size, FileType::Executable, 128) != ImageError::Success)
                return "invalid ELF64 AMD64 executable header or program table";
            Uint64 minimum = ~Uint64{0}, maximum = 0;
            bool executable_entry = false;
            const Header& header = *parsed.FileHeader;
            for (Uint64 i = 0; i < header.ProgramHeaderCount; ++i) {
                const ProgramHeader& segment = parsed.Programs[i];
                // No interpreter, dynamic linking, or TLS bootstrap in the firmware loader.
                if (segment.Type == ProgramType::Interpreter || segment.Type == ProgramType::Dynamic ||
                    segment.Type == ProgramType::Tls ||
                    (segment.Type == ProgramType::GnuStack && (segment.Flags & Execute) != 0))
                    return "unsupported kernel program header";
                if (segment.Type != ProgramType::Load) continue;
                if (!ValidLoadRange(segment, size) || !ValidLoadPermissions(segment))
                    return "invalid kernel load range or permissions";
                if (segment.MemorySize == 0) continue;
                if (segment.PhysicalAddress != segment.VirtualAddress ||
                    segment.PhysicalAddress < BootPageSize ||
                    segment.PhysicalAddress % BootPageSize != 0 ||
                    segment.Offset % BootPageSize != 0 ||
                    segment.PhysicalAddress >= (1ULL << 47))
                    return "kernel load address violates the identity-entry contract";
                const Uint64 end = segment.PhysicalAddress + segment.MemorySize;
                if (end > (1ULL << 47)) return "kernel load range exceeds the low canonical address space";
                const Uint64 aligned_end = (end + BootPageSize - 1) & ~(BootPageSize - 1);
                for (Uint64 j = 0; j < i; ++j) {
                    const ProgramHeader& prior = parsed.Programs[j];
                    if (prior.Type != ProgramType::Load || prior.MemorySize == 0) continue;
                    const Uint64 prior_end = (prior.PhysicalAddress + prior.MemorySize + BootPageSize - 1) & ~(BootPageSize - 1);
                    if (segment.PhysicalAddress < prior_end && prior.PhysicalAddress < aligned_end)
                        return "kernel load pages overlap";
                }
                if (segment.PhysicalAddress < minimum) minimum = segment.PhysicalAddress;
                if (aligned_end > maximum) maximum = aligned_end;
                ++load_count;
                if ((segment.Flags & Execute) && header.Entry >= segment.VirtualAddress &&
                    header.Entry - segment.VirtualAddress < segment.FileSize)
                    executable_entry = true;
            }
            if (!executable_entry || load_count == 0 || maximum <= minimum ||
                maximum - minimum > KernelImageMaximumBytes)
                return "invalid kernel entry or allocation span";
            Image.FileHeader = parsed.FileHeader;
            Image.Programs = parsed.Programs;
            Allocation.Base = minimum;
            Allocation.Size = maximum - minimum;
            Entry = header.Entry;
            LoadCount = load_count;
            return nullptr;
        }
    };
}
