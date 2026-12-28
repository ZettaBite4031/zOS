#include <Kernel/Devices/Dma.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Devices {
    using namespace Memory;

    namespace {
        void Clear(VirtualAddress base, Uint64 length) noexcept {
            auto* bytes = reinterpret_cast<volatile Uint8*>(base.Value());
            for (Uint64 i = 0; i < length; i++) bytes[i] = 0;
        }
    }

    bool DmaAllocation::Allocate(State& memory, Platform::IOMMU::Remapper& iommu, const Device& device, Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept {
        if (IsAllocated() || !ValidDmaRequest(pages, maximum_address)) return false;
        PhysicalAllocationConstraints constraints{};
        constraints.MaximumAddress = PhysicalAddress(iommu.IsActive() ? Dma32AddressLimit : maximum_address);
        // Exercise translation beyond EDU's physical address mask in the Q35 fixture.
        if (iommu.IsActive()) constraints.MinimumAddress = PhysicalAddress(0x10000000);
        if (memory.Physical.AllocateContiguous(pages, m_Backing, constraints) != PhysicalAllocationError::Success)
            return false;

        const auto base = Layout::DirectMapAddress(m_Backing.Base());
        if (base.IsNull() || !ValidDmaSpan(m_Backing.Base().Value(), m_Backing.SizeBytes(), constraints.MaximumAddress.Value()))
            Diagnostics::Fatal("DMA", "Invalid DMA allocation");

        for (Uint64 i = 0; i < m_Backing.PageCount(); i++) {
            const auto mapping = memory.KernelPageMap.Translate(base + i * PageSize);
            if (!mapping.Mapped || mapping.Physical != m_Backing.Base() + i * PageSize ||
                mapping.Options.Access != (PageAccess::Read | PageAccess::Write | PageAccess::Global) ||
                mapping.Options.Cache != CachePolicy::WriteBack)
                Diagnostics::Fatal("DMA", "Invalid coherent DMA mapping");
        }

        Clear(base, m_Backing.SizeBytes());
        m_DeviceAddress = m_Backing.Base().Value();
        if (iommu.IsActive() && !iommu.Map(device, m_Backing, maximum_address, m_DeviceAddress)) {
            if (memory.Physical.Release(m_Backing) != PhysicalAllocationError::Success)
                Diagnostics::Fatal("DMA", "DMA mapping rollback failed");
            m_DeviceAddress = 0;
            return false;
        }
        m_Iommu = &iommu;
        m_Device = &device;
        buffer = { reinterpret_cast<void*>(base.Value()), m_DeviceAddress, m_Backing.SizeBytes() };
        return true;
    }

    bool DmaAllocation::Release(State& memory) noexcept {
        if (!IsAllocated()) return false;
        if (m_Iommu == nullptr || m_Device == nullptr ||
            (m_Iommu->IsActive() && !m_Iommu->Unmap(*m_Device, m_DeviceAddress, m_Backing.PageCount())))
            Diagnostics::Fatal("DMA", "DMA translation revocation failed");
        Clear(Layout::DirectMapAddress(m_Backing.Base()), m_Backing.SizeBytes());
        if (memory.Physical.Release(m_Backing) != PhysicalAllocationError::Success)
            Diagnostics::Fatal("DMA", "DMA allocation release failed");
        m_Iommu = nullptr;
        m_Device = nullptr;
        m_DeviceAddress = 0;
        return true;
    }
}
