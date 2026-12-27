#include <Kernel/Platform/PCI.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Memory/MMIO.hpp>

namespace Zos::Kernel::Platform::PCI {
    namespace {
        using namespace Memory;

        struct __attribute__((packed)) Allocation final {
            Uint64 Base;
            Uint16 Segment;
            Uint8 FirstBus;
            Uint8 LastBus;
            Uint32 Reserved;
        };

        static_assert(sizeof(Allocation) == 16);
        
        inline constexpr Uint64 BusBytes{ 1ULL << 20 };
        inline constexpr Uint32 MaximumAllocations{ 8 };

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("PCI", reason);
        }

        struct Bus final {
            Uint8 Number{};
            Uint8 Limit{};
            Objects::ObjectId Parent{};
        };

        void Scan(const Allocation& allocation, Memory::State& memory, Devices::DeviceManager& devices) noexcept {
            Bus pending[256]{};
            bool queued[256]{};
            Uint32 head{}, tail{ 1 };
            pending[0] = { allocation.FirstBus, allocation.LastBus, 0 };
            queued[allocation.FirstBus] = true;

            while (head < tail) {
                const auto bus = pending[head++];
                // MCFG bases address bus zero, including allocations beginning at a nonzero bus.
                const PhysicalAddress physical(allocation.Base + static_cast<Uint64>(bus.Number) * BusBytes);
                for (Uint64 offset = 0; offset < BusBytes; offset += PageSize) {
                    const auto direct = Layout::DirectMapAddress(physical + offset);
                    Require(direct.IsNull() || !memory.KernelPageMap.Translate(direct).Mapped, "ECAM overlaps direct-mapped memory");
                }
                MmioMapping mapping{};
                Require(mapping.Initialize(memory.MmioAddresses, memory.KernelPageMap, physical, BusBytes / PageSize) == MmioMappingError::Success, "ECAM mapping failed");

                for (Uint32 slot = 0; slot < 32; slot++) {
                    Uint32 functions = 1;
                    for (Uint32 function = 0; function < functions; function++) {
                        const auto address = mapping.Base() + (slot << 15) + (function << 12);
                        const auto* registers = reinterpret_cast<const volatile Uint32*>(address.Value());
                        const Uint32 id = registers[0];
                        if ((id & 0xFFFF) == 0xFFFF) continue;
                        const Uint32 type = registers[3];
                        const Uint8 header = static_cast<Uint8>(type >> 16);
                        if (function == 0 && (header & 0x80) != 0) functions = 8;

                        const Uint32 classification = registers[2];
                        ABI::PciDeviceInformation information{
                            .Segment = allocation.Segment,
                            .Bus = bus.Number,
                            .Device = static_cast<Uint8>(slot),
                            .Function = static_cast<Uint8>(function),
                            .Revision = static_cast<Uint8>(classification),
                            .VendorId = static_cast<Uint16>(id),
                            .DeviceId = static_cast<Uint16>(id >> 16),
                            .Class = static_cast<Uint8>(classification >> 24),
                            .Subclass = static_cast<Uint8>(classification >> 16),
                            .ProgrammingInterface = static_cast<Uint8>(classification >> 8),
                            .HeaderType = static_cast<Uint8>(header & 0x7F),
                            .Command = static_cast<Uint16>(registers[1]),
                        };

                        const Uint32 bars = information.HeaderType == 0 ? 6 : information.HeaderType == 1 ? 2 : 0;
                        for (Uint32 i = 0; i < bars; i++) information.Bars[i] = registers[4 + i];
                        
                        const PhysicalSpan ecam{
                            PhysicalAddress(allocation.Base + static_cast<Uint64>(allocation.FirstBus) * BusBytes),
                            (static_cast<Uint64>(allocation.LastBus) - allocation.FirstBus + 1) * (BusBytes / PageSize),
                        };

                        const auto* device = devices.Add(information, bus.Parent, physical + (slot << 15) + (function << 12), ecam);
                        Require(device != nullptr, "Device inventory exhausted.");

                        Diagnostics::Write("[zOS/PCI] ");
                        Diagnostics::WriteHex(information.Segment);
                        Diagnostics::Write(":");
                        Diagnostics::WriteHex(information.Bus);
                        Diagnostics::Write(":");
                        Diagnostics::WriteHex(slot);
                        Diagnostics::Write(".");
                        Diagnostics::WriteDecimal(function);
                        Diagnostics::Write(" ID ");
                        Diagnostics::WriteHex(id);
                        Diagnostics::Write("\n");

                        if (information.HeaderType != 1 || information.Class != 6 || information.Subclass != 4) continue;
                        const Uint32 buses = registers[6];
                        const Uint8 primary = static_cast<Uint8>(buses);
                        const Uint8 secondary = static_cast<Uint8>(buses >> 8);
                        const Uint8 subordinate = static_cast<Uint8>(buses >> 16);
                        if (secondary == 0 && subordinate == 0) continue; // Firmware did not configure this bridge.
                        Require(primary == bus.Number && secondary > primary && secondary <= subordinate &&
                            subordinate <= bus.Limit && !queued[secondary] && tail < 256, "Invalid PCI bridge topology.");
                        queued[secondary] = true;
                        pending[tail++] = { secondary, subordinate, device->Id() };
                    }
                }

                Require(mapping.Release() == MmioMappingError::Success, "ECAM release failed");
            }
        }
    }

    void Enumerate(const ACPI::TableDirectory& tables, Memory::State& memory, Devices::DeviceManager& devices) noexcept {
        Require(devices.Count() == 0 && memory.KernelPageMap.IsActive(), "Invalid PCI initialization state.");
        const auto* header = tables.FindTable({ 'M', 'C', 'F', 'G' });
        if (header == nullptr) {
            Diagnostics::Write("[zOS/PCI] No ECAM table; PCI discovery unavailable.\n");
            return;
        }
        constexpr Uint64 header_size{ sizeof(ACPI::DescriptionHeader) + 8 };
        Require(header->Length > header_size && (header->Length - header_size) % sizeof(Allocation) == 0, "Invalid MCFG length.");
        const Uint64 count = (header->Length - header_size) / sizeof(Allocation);
        Require(count <= MaximumAllocations, "Too many MCFG allocations.");
        const auto* bytes = reinterpret_cast<const Uint8*>(header);
        for (Uint64 i = sizeof(ACPI::DescriptionHeader); i < header_size; i++) 
            Require(bytes[i] == 0, "Invalid MCFG reserved field.");
        const auto* allocations = reinterpret_cast<const Allocation*>(bytes + header_size);
        for (Uint64 i = 0; i < count; i++) {
            const auto& entry = allocations[i];
            Require(entry.Base != 0 && entry.Base % BusBytes == 0 && entry.FirstBus <= entry.LastBus &&
                entry.Reserved == 0 && entry.Base <= MaximumValue - (static_cast<Uint64>(entry.LastBus) + 1) * BusBytes,
                "Invalid MCFG allocation.");
            for (Uint32 j = 0; j < i; j++) {
                const auto& previous = allocations[j];
                const Uint64 start = entry.Base + entry.FirstBus * BusBytes;
                const Uint64 end = entry.Base + (static_cast<Uint64>(entry.LastBus) + 1) * BusBytes;
                const Uint64 previous_start = previous.Base + previous.FirstBus * BusBytes;
                const Uint64 previous_end = previous.Base + (static_cast<Uint64>(previous.LastBus) + 1) * BusBytes;
                Require((entry.Segment != previous.Segment || entry.LastBus < previous.FirstBus ||
                    entry.FirstBus > previous.LastBus) && (end <= previous_start || start >= previous_end),
                    "Overlapping MCFG allocations.");
            }
        }
        for (Uint64 i = 0; i < count; i++) Scan(allocations[i], memory, devices);
        Diagnostics::Write("[zOS/PCI] Discovery complete. Devices: ");
        Diagnostics::WriteDecimal(devices.Count());
        Diagnostics::Write("\n");
    }
}
