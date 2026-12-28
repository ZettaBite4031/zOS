#include <Kernel/Platform/IOMMU/Remapper.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Platform/ACPI/DMAR.hpp>

namespace Zos::Kernel::Platform::IOMMU {
    namespace {
        constexpr Uint32 GlobalCommand{ 0x18}, GlobalStatus{ 0x1C }, RootAddress{ 0x20 }, ContextCommand{ 0x28 };
        constexpr Uint32 FaultStatus{ 0x34 }, FaultEventControl{ 0x38 };
        constexpr Uint32  TranslationEnable{ 1u << 31 }, SetRoot{ 1u << 30 };
        constexpr Uint64 InvalidateRequest{ 1ULL << 63 }, GlobalInvalidate{ 1ULL << 60 };

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("IOMMU", reason);
        }

        volatile Uint64* Table(PhysicalAddress physical) noexcept {
            const auto address = Layout::DirectMapAddress(physical);
            Require(!address.IsNull(), "Translation table outside direct map");
            return reinterpret_cast<volatile Uint64*>(address.Value());
        }

        void Clear(volatile Uint64* entries, Uint64 pages) noexcept {
            for (Uint64 i = 0; i < pages * PageSize / sizeof(Uint64); i++) entries[i] = 0;
        }

        bool Edu(const Devices::Device& device) noexcept {
            const auto& info = device.Information();
            return info.VendorId == 0x1234 && info.DeviceId == 0x11E8;
        }

        // The initial Q35 target owns no live firmware I/O after ExitBootServices.
        // Disable endpoint bus mastering before replacing the DMA translation policy.
        void Quiesce(State& memory, const Devices::DeviceManager& devices) noexcept {
            for (Uint32 i = 0; i < devices.Count(); i++) {
                const auto& device = devices.At(i);
                if (device.Information().HeaderType != 0) continue;
                MmioMapping mapping{};
                Require(mapping.Initialize(memory.MmioAddresses, memory.KernelPageMap, device.Configuration(), 1) == MmioMappingError::Success, "PCI command mapping failed");
                auto* command = reinterpret_cast<volatile Uint16*>(mapping.Base().Value() + 4);
                *command = static_cast<Uint16>(*command & ~4u);
                Require((*command & 4u) == 0 && mapping.Release() == MmioMappingError::Success, "PCI bus mastering could not be disabled.");
            }
        }
    }

    Uint32 Remapper::Read32(Uint32 offset) const noexcept { return *reinterpret_cast<volatile Uint32*>(m_Registers.Base().Value() + offset); }
    Uint64 Remapper::Read64(Uint32 offset) const noexcept { return *reinterpret_cast<volatile Uint64*>(m_Registers.Base().Value() + offset); }

    void Remapper::Write32(Uint32 offset, Uint32 value) noexcept { *reinterpret_cast<volatile Uint32*>(m_Registers.Base().Value() + offset) = value; }
    void Remapper::Write64(Uint32 offset, Uint64 value) noexcept { *reinterpret_cast<volatile Uint64*>(m_Registers.Base().Value() + offset) = value; }

    void Remapper::Flush(const volatile Uint64* entries, Uint64 bytes) const noexcept {
        const auto* begin = reinterpret_cast<const volatile Uint8*>(entries);
        for (Uint64 i = 0; i < bytes; i+= m_CacheLine) asm volatile("clflush (%0)" :: "r"(begin + i) : "memory");
        asm volatile("mfence" ::: "memory");
    }

    void Remapper::Invalidate(bool context) noexcept {
        const auto start = m_Clock->Milliseconds();
        if (context) {
            Write64(ContextCommand, InvalidateRequest | (1ULL << 61));
            while ((Read64(ContextCommand) & InvalidateRequest) != 0)
                Require(m_Clock->Milliseconds() - start < 1000, "Context invalidation timeout!");
            Require(((Read64(ContextCommand) >> 59) & 3) == 1, "Context invalidation rejected");
        }
        Write64(m_Iotlb, InvalidateRequest | GlobalInvalidate);
        while ((Read64(m_Iotlb) & InvalidateRequest) != 0)
            Require(m_Clock->Milliseconds() - start < 1000, "IOTLB invalidation timeout!");
        Require(((Read64(m_Iotlb) >> 57) & 7) == 1, "IOTLB invalidation rejected");
    }

    void Remapper::Initialize(const ACPI::TableDirectory& tables, State& memory, const Devices::DeviceManager& devices, const Time::MonotonicClock& clock) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Require(m_Clock == nullptr && clock.IsInitialized(), "Invalid remapper initialization");
        m_Clock = &clock;
        const auto* header = tables.FindTable(ACPI::DmarSignature);
        if (header == nullptr) {
            Diagnostics::Write("[zOS/IOMMU] DMAR absent; untranslated fixture DMA only.\n");
            return;
        }

        ACPI::DmarInformation information{};
        Require(ACPI::ParseDmar(reinterpret_cast<const Uint8*>(header), header->Length, information) &&
            tables.FindTable(ACPI::DmarSignature, 1) == nullptr, "Unsupported DMAR topology");
        // The first backend only admits the Q35 remapping aperture.
        Require(information.RegisterBase == 0xFED90000 && !memory.KernelPageMap.Translate(
            Layout::DirectMapAddress(PhysicalAddress(information.RegisterBase))).Mapped, "Invalid remapping aperture");
        Require(m_Registers.Initialize(memory.MmioAddresses, memory.KernelPageMap, PhysicalAddress(information.RegisterBase), 1) == MmioMappingError::Success, "Remapping registers unavailable");

        const auto capability = Read64(8);
        const auto extended = Read64(0x10);
        Require((Read32(0) & 0xF0) != 0 && (capability & (1ULL << 9)) != 0 &&
            (capability & (1ULL << 4)) == 0 && ((capability >> 16) & 0x3F) >= 38 &&
            (Read32(GlobalStatus) &(TranslationEnable | (1u << 26) | (1u << 25))) == 0, "Unsupported remapping capabilities or firmware ownership");
        m_PhysicalLimits = (1ULL << information.HostAddressWidth) - 1;
        m_Iotlb = static_cast<Uint32>(((extended >> 8) & 0x3FF) * 16 + 8);
        m_FaultOffset = static_cast<Uint32>(((capability >> 24) & 0x3FF) * 16);
        m_FaultCount = static_cast<Uint32>(((capability >> 40) & 0xFF) + 1);
        Require(m_Iotlb >= 0x40 && m_Iotlb <= PageSize - 8 && m_FaultOffset >= 0x40 &&
            m_FaultOffset + m_FaultCount * 16 <= PageSize &&
            (m_Iotlb + 8 <= m_FaultOffset || m_Iotlb - 8 >= m_FaultOffset + m_FaultCount * 16), "Invalid remapping register offsets");

        Uint32 eax{ 1 }, ebx{}, ecx{}, edx{};
        asm volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
        m_CacheLine = ((ebx >> 8) & 0xFF) * 8;
        Require((edx & (1u << 19)) != 0 && m_CacheLine != 0 && PageSize % m_CacheLine == 0, "Translation cache flush unavailable");
        Quiesce(memory, devices);
        Write32(FaultEventControl, 1u << 31);
        Require(FaultFree(), "Unexpected firmware DMA fault");

        auto constraints = PhysicalAllocationConstraints::Dma32();
        Require(memory.Physical.AllocateContiguous(2, m_Root, constraints) == PhysicalAllocationError::Success, "Root table allocation failed");
        auto* root = Table(m_Root.Base());
        auto* contexts = Table(m_Root.Base() + PageSize);
        Clear(root, 2);
        root[0] = (m_Root.Base() + PageSize).Value() | 1;

        Uint32 count{};
        for (Uint32 i = 0; i < devices.Count(); i++) {
            const auto& device = devices.At(i);
            if (!Edu(device)) continue;
            Require(count < MaximumDomains && DirectRequester(device.Information(), device.Parent() != 0), "EDU requester is not independently isolated");
            auto& domain = m_Domains[count];
            domain.Device = device.Id();
            domain.Requester = RequesterId(device.Information());
            Require(information.CoversRoot(domain.Requester), "EDU requester is outside remapping scope");
            Require(contexts[domain.Requester * 2] == 0 && memory.Physical.AllocateContiguous(3, domain.Tables, constraints) ==
                PhysicalAllocationError::Success, "Domain table allocation failed");
            auto* entries = Table(domain.Tables.Base());
            Clear(entries, 3);
            entries[0] = TranslationEntry((domain.Tables.Base() + PageSize).Value());
            entries[512 + 1] = TranslationEntry((domain.Tables.Base() + 2 * PageSize).Value());
            contexts[domain.Requester * 2] = domain.Tables.Base().Value() | 1;
            contexts[domain.Requester * 2 + 1] = ContextEntry(count + 1);
            Flush(entries, 3 * PageSize);
            count++;
        }

        Require(count == MaximumDomains, "Unexpected DMA requester topology");
        Flush(root, 2 * PageSize);
        Write64(RootAddress, m_Root.Base().Value());
        Write32(GlobalCommand, SetRoot);
        auto start = clock.Milliseconds();
        while ((Read32(GlobalStatus) & SetRoot) == 0)
            Require(clock.Milliseconds() - start < 1000, "Root table activation timeout");
        Invalidate(true);
        Write32(GlobalCommand, TranslationEnable);
        start = clock.Milliseconds();
        while ((Read32(GlobalStatus) & TranslationEnable) == 0) 
            Require(clock.Milliseconds() - start < 1000, "DMA translation activation timeout");
        m_Active = true;
        Require(FaultFree(), "Unexpected remapping activation fault");
        Diagnostics::Write("[zOS/IOMMU] VT-d translation active; two isolated EDU requesters.\n");
    }

    Remapper::Domain* Remapper::Find(const Devices::Device& device) noexcept {
        if (!m_Active) return nullptr;
        for (auto& domain : m_Domains) 
            if (domain.Device == device.Id() && domain.Requester == RequesterId(device.Information())) return &domain;
        return nullptr;
    }

    bool Remapper::Map(const Devices::Device& device, const PhysicalAllocation& backing, Uint64 limit, Uint64& address, bool probe) noexcept {
        auto* domain = Find(device);
        const Uint32 slot = probe ? 1 : 0;
        if (domain == nullptr || !backing.IsValid() || domain->Pages[slot] != 0) return false;
        const auto base = WindowAddress(static_cast<Uint32>(domain - m_Domains), probe);
        if (!ValidMapping(base, backing.Base().Value(), backing.PageCount(), limit, m_PhysicalLimits)) return false;
        auto* entries = Table(domain->Tables.Base() + 2 * PageSize);
        for (Uint64 i = 0; i < backing.PageCount(); i++) {
            Require(entries[LeafIndex(base) + i] == 0, "Occupied DMA page entry");
            entries[LeafIndex(base) + i] = TranslationEntry((backing.Base() + i * PageSize).Value());
        }
        Flush(entries, PageSize);
        Invalidate(false);
        domain->Pages[slot] = backing.PageCount();
        address = base;
        return true;
    }

    bool Remapper::Unmap(const Devices::Device& device, Uint64 address, Uint64 pages) noexcept {
        auto* domain = Find(device);
        if (domain == nullptr) return false;
        const Uint32 slot = address == ProbeBase ? 1 : 0;
        if (address != WindowAddress(static_cast<Uint32>(domain - m_Domains), slot != 0) ||
            pages == 0 || pages != domain->Pages[slot]) return false;
        auto* entries = Table(domain->Tables.Base() + 2 * PageSize);
        for (Uint64 i = 0; i < pages; i++) entries[LeafIndex(address) + i] = 0;
        Flush(entries, PageSize);
        Invalidate(false);
        domain->Pages[slot] = 0;
        return true;
    }

    bool Remapper::FaultFree() const noexcept {
        return !m_Registers.IsMapped() || (Read32(FaultStatus) & 0x7F) == 0;
    }

    bool Remapper::ConsumeWriteFault(const Devices::Device& device, Uint64 address) noexcept {
        if (!m_Active) return false;
        const Uint32 status = Read32(FaultStatus);
        if ((status & 3) != 2) return false;
        Uint32 matches{};
        for (Uint32 i = 0; i < m_FaultCount; i++) {
            const auto offset = m_FaultOffset + i * 16;
            const auto high = Read64(offset + 8);
            if ((high & (1ULL << 63)) == 0) continue;
            if (!MatchesWriteFault(Read64(offset), high, RequesterId(device.Information()), address)) return false;
            matches++;
            Write64(offset + 8, 1ULL << 63);
        }
        if (matches != 1 || !FaultFree()) return false;
        Diagnostics::Write("[zOS/IOMMU] Expected write fault, requester ");
        Diagnostics::WriteHex(RequesterId(device.Information()));
        Diagnostics::Write(", IOVA ");
        Diagnostics::WriteHex(address);
        Diagnostics::Write("\n");
        return true;
    }
}