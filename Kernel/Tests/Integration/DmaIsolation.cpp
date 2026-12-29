#include <Kernel/Devices/Resources.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Tests::Integration {
    using namespace Memory;

    namespace {
        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("IOMMU", reason);
        }

        void Transfer(const ABI::DeviceResources& access, Uint32 source, Uint32 destination, Uint32 direction) noexcept {
            auto* context = access.Context;
            Uint32 command{};
            Require(access.Read(context, 0x98, 4, &command) && (command & 1) == 0 &&
                access.Write(context, 0x80, 4, source) && access.Write(context, 0x88, 4, destination) &&
                access.Write(context, 0x90, 4, 4), "DMA test registers rejected");
            asm volatile("mfence" ::: "memory");
            const auto start = access.Milliseconds(context);
            Require(access.Write(context, 0x98, 4, 1 | direction), "DMA test start rejected");
            do {
                Require(access.Read(context, 0x98, 4, &command), "DMA test completion unavailable");
                if ((command & 1) == 0) {
                    asm volatile("mfence" ::: "memory");
                    return;
                }
                Require(access.Milliseconds(context) - start < 5000, "DMA test timeout; memory retained");
                asm volatile("pause");
            } while (true);
        }

        void Check(const volatile Uint32* bytes, Uint32 first, Uint32 remainder) noexcept {
            Require(bytes[0] == first, "DMA scratch sentinel changed");
            for (Uint64 i = 1; i < PageSize / sizeof(Uint32); i++)
                Require(bytes[i] == remainder, "DMA scratch page corrupted");
        }
    }

    void VerifyDmaIsolation(State& memory, Devices::DeviceManager& devices, const Time::MonotonicClock& clock,
        Platform::IOMMU::Remapper& iommu) noexcept {
        Require(iommu.IsActive() && iommu.FaultFree(), "DMA isolation test unavailable");
        Devices::Device* first{}, *second{};
        for (Uint32 i = 0; i < devices.Count(); i++) {
            auto& device = devices.At(i);
            if (device.Information().VendorId != 0x1234 || device.Information().DeviceId != 0x11E8) continue;
            if (first == nullptr) first = &device;
            else if (second == nullptr) second = &device;
            else Require(false, "Unexpected EDU test count");
        }
        Require(first != nullptr && second != nullptr, "Missing independent DMA test devices");
        const auto free = memory.Physical.Statistics().FreePages;
        const auto reserved = memory.MmioAddresses.Statistics().ReservedPages;
        const auto mapped = memory.KernelPageMap.Statistics().MappedPages;

        constexpr Uint64 Limit{ 0x0FFFFFFF };
        constexpr Uint32 DeviceBuffer{ 0x40000 }, Sentinel{ 0x5AA55AA5 }, Pattern{ 0xC01DF00D };
        PhysicalAllocation scratch{};
        Require(memory.Physical.AllocatePage(scratch, PhysicalAllocationConstraints::Dma32()) == PhysicalAllocationError::Success,
            "DMA scratch allocation failed");
        auto* bytes = reinterpret_cast<volatile Uint32*>(Layout::DirectMapAddress(scratch.Base()).Value());
        for (Uint64 i = 0; i < PageSize / sizeof(Uint32); i++) bytes[i] = Sentinel;

        Uint64 peer_address{};
        Require(iommu.Map(*second, scratch, Limit, peer_address), "Peer DMA map failed");
        Devices::ResourceSession session{};
        Require(session.Initialize(memory, *first, clock, iommu, Limit, ABI::DriverDmaPolicy::AllowUntranslated,
            [](const ABI::DeviceResources* access) noexcept {
                Uint32 command{};
                return access->Read(access->Context, 0x98, 4, &command) && (command & 1) == 0;
            }, PhysicalAddress(0x10000000)), "DMA test session failed");
        const auto access = session.Interface();
        ABI::DmaBuffer buffer{};
        Require(access.Acquire(access.Context, 0) && access.AllocateDMA(access.Context, 1, Limit, &buffer) &&
            buffer.DeviceAddress != peer_address, "DMA test allocation failed");
        const auto physical = memory.KernelPageMap.Translate(VirtualAddress(reinterpret_cast<Uint64>(buffer.VirtualBase)));
        Require(physical.Mapped && physical.Physical.Value() > Limit && buffer.DeviceAddress <= Limit &&
            buffer.DeviceAddress != physical.Physical.Value(), "DMA address translation not exercised");

        *static_cast<volatile Uint32*>(buffer.VirtualBase) = Pattern;
        Require(access.SetBusMaster(access.Context, true), "DMA test bus mastering failed");
        Transfer(access, static_cast<Uint32>(buffer.DeviceAddress), DeviceBuffer, 0);
        Require(iommu.FaultFree(), "Authorized DMA read faulted");
        Transfer(access, DeviceBuffer, static_cast<Uint32>(peer_address), 2);
        Require(iommu.ConsumeWriteFault(*first, peer_address), "Cross-domain DMA fault missing");
        Check(bytes, Sentinel, Sentinel);

        Require(access.SetBusMaster(access.Context, false), "DMA test quiescence failed");
        Uint64 probe_address{};
        Require(iommu.Map(*first, scratch, Limit, probe_address, true) &&
            access.SetBusMaster(access.Context, true), "DMA probe map failed");
        Transfer(access, DeviceBuffer, static_cast<Uint32>(probe_address), 2);
        Require(iommu.FaultFree(), "Authorized DMA write faulted");
        Check(bytes, Pattern, Sentinel);
        Require(access.SetBusMaster(access.Context, false) && iommu.Unmap(*first, probe_address, 1), "DMA probe revocation failed");

        bytes[0] = Sentinel;
        Require(access.SetBusMaster(access.Context, true), "DMA revocation test bus mastering failed");
        Transfer(access, DeviceBuffer, static_cast<Uint32>(probe_address), 2);
        Require(iommu.ConsumeWriteFault(*first, probe_address), "Revoked DMA access did not fault");
        Check(bytes, Sentinel, Sentinel);

        Require(access.SetBusMaster(access.Context, false) && access.ReleaseDMA(access.Context) &&
            access.Release(access.Context) && session.Close() && iommu.Unmap(*second, peer_address, 1), "DMA test resource release failed");
        for (Uint64 i = 0; i < PageSize / sizeof(Uint32); i++) bytes[i] = 0;
        Require(memory.Physical.Release(scratch) == PhysicalAllocationError::Success &&
            memory.Physical.Statistics().FreePages == free && memory.MmioAddresses.Statistics().ReservedPages == reserved &&
            memory.KernelPageMap.Statistics().MappedPages == mapped && iommu.FaultFree(), "DMA isolation test resource leak");
        Diagnostics::Write("[zOS/IOMMU] Isolation self-test passed.\n");
    }
}
