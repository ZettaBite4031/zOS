#include <Kernel/Runtime/Entry.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>

#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Runtime {
    [[noreturn]] void Enter(Services::ServiceManager& services) noexcept {
        Diagnostics::Write("[zOS/Kernel] Permanent kernel runtime entered.\n");

        for (;;) {
            const Services::ServiceManagerError service_error = services.Poll();
            if (service_error != Services::ServiceManagerError::Success)
                Diagnostics::Fatal("Service", Services::ServiceManager::Describe(service_error));
            __asm__ volatile("hlt");
        }
    }
}
