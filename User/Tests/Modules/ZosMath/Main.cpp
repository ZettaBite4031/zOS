#include <ABI/Modules.hpp>

namespace {
    unsigned long long g_Initialized{};

    __attribute__((constructor)) void Initialize() noexcept {
        g_Initialized = 0x5A444C4D41544831ULL;
    }

    __attribute__((destructor)) void Finalize() noexcept {
        g_Initialized = 0;
    }
}

extern "C" __attribute__((visibility("default"))) unsigned long long ZosMathAdd(unsigned long long left, unsigned long long right) noexcept {
    return g_Initialized == 0x5A444C4D41544831ULL ? left + right : ~0ULL;
}

extern "C" __attribute__((visibility("default"), used, section(".zos.module")))
const Zos::ABI::ZdlDescriptor __zos_zdl_descriptor{
    .Version = { .Major = 1, .Minor = 0, .Patch = 0, .Reserved = 0 },
    .Name = "zos.math@1.zdl",
};
