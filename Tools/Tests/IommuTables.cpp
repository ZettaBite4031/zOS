#include <Kernel/Platform/ACPI/DMAR.hpp>
#include <Kernel/Platform/IOMMU/Translation.hpp>

#include <cassert>
#include <cstdio>

namespace {
    using namespace Zos::Kernel;
    using namespace Zos::Kernel::Memory;

    void Write(Uint8* bytes, Uint64 offset, Uint64 value, Uint32 size) {
        for (Uint32 i = 0; i < size; i++) bytes[offset + i] = static_cast<Uint8>(value >> (i * 8));
    }

    void Checksum(Uint8* bytes, Uint64 size) {
        bytes[9] = 0;
        Uint8 sum{};
        for (Uint64 i = 0; i < size; i++) sum = static_cast<Uint8>(sum + bytes[i]);
        bytes[9] = static_cast<Uint8>(0 - sum);
    }

    void Header(Uint8* bytes, Uint64 size) {
        bytes[0] = 'D'; bytes[1] = 'M'; bytes[2] = 'A'; bytes[3] = 'R';
        Write(bytes, 4, size, 4);
        bytes[36] = 38;
        Write(bytes, 50, 16, 2);
        bytes[52] = 1;
        Write(bytes, 56, 0xFED90000, 8);
        Checksum(bytes, size);
    }
}

int main() {
    using namespace Zos::Kernel::Platform::ACPI;
    using namespace Zos::Kernel::Platform::IOMMU;
    Uint8 bytes[80]{};
    Header(bytes, 64);
    DmarInformation info{};
    assert(ParseDmar(bytes, 64, info));
    assert(info.RegisterBase == 0xFED90000 && info.HostAddressWidth == 39);
    assert(!ParseDmar(bytes, 63, info));
    assert(!ParseDmar(bytes, 47, info));
    bytes[9] ^= 1;
    assert(!ParseDmar(bytes, 64, info));
    Header(bytes, 64);
    Write(bytes, 50, 0, 2);
    Checksum(bytes, 64);
    assert(!ParseDmar(bytes, 64, info));
    Header(bytes, 64);
    bytes[52] = 0;
    Checksum(bytes, 64);
    assert(!ParseDmar(bytes, 64, info));
    Header(bytes, 64);
    Write(bytes, 56, 0xFED90001, 8);
    Checksum(bytes, 64);
    assert(!ParseDmar(bytes, 64, info));
    Header(bytes, 80);
    Write(bytes, 64, 1, 2);
    Write(bytes, 66, 16, 2);
    Checksum(bytes, 80);
    assert(!ParseDmar(bytes, 80, info));
    Header(bytes, 72);
    Write(bytes, 50, 24, 2);
    bytes[64] = 3; bytes[65] = 8;
    Checksum(bytes, 72);
    assert(ParseDmar(bytes, 72, info) && info.CoversRoot(25));
    bytes[52] = 0;
    bytes[64] = 1; bytes[70] = 3; bytes[71] = 1;
    Checksum(bytes, 72);
    assert(ParseDmar(bytes, 72, info) && info.CoversRoot(25) && !info.CoversRoot(26));
    bytes[65] = 0;
    Checksum(bytes, 72);
    assert(!ParseDmar(bytes, 72, info));

    const Zos::ABI::PciDeviceInformation device{ .Device = 3, .Function = 1 };
    assert(DirectRequester(device, false));
    assert(!DirectRequester(device, true));
    assert(RequesterId(device) == 25);
    assert(WindowAddress(0, false) == 0x200000 && WindowAddress(1, false) == 0x210000);
    assert(WindowAddress(0, true) == 0x220000);
    assert(LeafIndex(WindowAddress(0, false)) == 0 && LeafIndex(WindowAddress(1, false)) == 16);
    assert(ContextEntry(1) == 0x101 && ContextEntry(2) == 0x201);
    assert(TranslationEntry(0x12345000) == 0x12345003);
    assert(ValidMapping(WindowBase, 0x18000000, 16, 0x0FFFFFFF, 0xFFFFFFFF));
    assert(!ValidMapping(WindowBase, 0x18000000, 17, 0x0FFFFFFF, 0xFFFFFFFF));
    assert(!ValidMapping(WindowBase, 0x18000001, 1, 0x0FFFFFFF, 0xFFFFFFFF));
    assert(!ValidMapping(WindowBase, 0x18000000, 1, WindowBase, 0xFFFFFFFF));
    assert(!ValidMapping(WindowBase, 0xFFFFF000, 2, 0x0FFFFFFF, 0xFFFFFFFF));
    assert(!ValidMapping(WindowBase, ~0ULL - 4095, 2, 0x0FFFFFFF, ~0ULL));
    const Uint64 fault = (1ULL << 63) | (5ULL << 32) | 25;
    assert(MatchesWriteFault(WindowBase, fault, 25, WindowBase));
    assert(!MatchesWriteFault(WindowBase, fault, 26, WindowBase));
    assert(!MatchesWriteFault(WindowBase, fault, 25, WindowBase + PageSize));
    assert(!MatchesWriteFault(WindowBase, fault | (1ULL << 62), 25, WindowBase));
    assert(!MatchesWriteFault(WindowBase, fault & ~(1ULL << 63), 25, WindowBase));
    std::puts("DMAR parsing, requester identity, translation entries, mapping ranges, and fault decoding verified.");
}
