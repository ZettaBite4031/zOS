// The same lifecycle regression runs at kernel boot and on the host.
// No production finalizer or reference logic is replaced.
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Objects/ObjectSelfTest.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace Zos::Kernel::Diagnostics {
    [[noreturn]] void Fatal(const char* area, const char* message) noexcept {
        std::fprintf(stderr, "%s: %s\n", area, message);
        std::abort();
    }
    void Write(const char* message) noexcept { std::fputs(message, stdout); }
}

int main() {
    using namespace Zos::Kernel;
    Architecture::AMD64::HostInterruptsEnabled = true;
    Objects::SelfTest::VerifyLifecycle();
    assert(Architecture::AMD64::InterruptsEnabled());
}
