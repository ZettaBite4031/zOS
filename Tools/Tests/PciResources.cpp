#include <Kernel/Platform/PCIResources.hpp>

#include <cassert>
#include <cstdio>

int main() {
    using namespace Zos::ABI;
    using namespace Zos::Kernel::Platform::PCI;

    ResourceInformation resource{};
    assert(DecodeResource(0xD0000000, 0, 0xFFF00000, 0, resource));
    assert(resource.Type == ResourceType::Memory32 && resource.Base == 0xD0000000 && resource.Length == 0x100000);
    assert(DecodeResource(0x0000000C, 0x8, 0xFC00000C, 0xFFFFFFFF, resource));
    assert(resource.Type == ResourceType::Memory64 && resource.Base == 0x800000000ULL &&
        resource.Length == 0x4000000 && resource.Prefetchable == 1);
    assert(DecodeResource(0xC001, 0, 0xFFFFFF01, 0, resource));
    assert(resource.Type == ResourceType::Port && resource.Base == 0xC000 && resource.Length == 0x100);
    assert(DecodeResource(0xC001, 0, 0x0000FF01, 0, resource) && resource.Length == 0x100);
    assert(DecodeResource(0, 0, 0, 0, resource) && resource.Type == ResourceType::None);
    assert(DecodeResource(0, 0, 0xFFFFF000, 0, resource) && resource.Length == 0x1000 && resource.Base == 0);
    assert(!DecodeResource(0xD0001000, 0, 0xFFF00000, 0, resource));
    assert(!DecodeResource(0xD0000000, 0, 0xFFF0F000, 0, resource));
    assert(!DecodeResource(0xD0000002, 0, 0xFFF00002, 0, resource));
    assert(!DecodeResource(0x10001, 0, 0xFFFFFF01, 0, resource));
    assert(!DecodeResource(0xD0000000, 0, 0xFFF00008, 0, resource));

    assert(ValidRegisterAccess(16, 0, 1));
    assert(ValidRegisterAccess(16, 2, 2));
    assert(ValidRegisterAccess(16, 12, 4));
    assert(!ValidRegisterAccess(16, 16, 1));
    assert(!ValidRegisterAccess(16, 14, 4));
    assert(!ValidRegisterAccess(16, 1, 4));
    assert(!ValidRegisterAccess(16, 0, 8));
    assert(!ValidRegisterAccess(16, 0, 0));
    assert(!ValidRegisterAccess(16, ~0ULL, 4));
    assert(Overlaps(0x1000, 0x1000, 0x1800, 0x1000));
    assert(Overlaps(0x1800, 0x1000, 0x1000, 0x1000));
    assert(!Overlaps(0x1000, 0x1000, 0x2000, 0x1000));
    assert(!Overlaps(0, 0, 0, 1));
    assert(Overlaps(~0ULL - 3, 4, ~0ULL, 1));
    std::puts("PCI BAR decoding, resource ranges, and register bounds verified.");
}
