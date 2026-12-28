#include <ABI/Modules.hpp>

extern "C" __attribute__((visibility("default"))) unsigned long long ZosMissingValue() noexcept {
    return 1;
}

extern "C" __attribute__((visibility("default"), used, section(".zos.module")))
const Zos::ABI::ZdlDescriptor __zos_zdl_descriptor{
    .Version = { .Major = 1, .Minor = 0, .Patch = 0, .Reserved = 0 },
    .Name = "zos.missing@1.zdl",
};
