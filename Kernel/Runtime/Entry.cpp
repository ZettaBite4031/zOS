#include <Kernel/Runtime/Entry.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>

#include <Kernel/Kernel.hpp>

#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Runtime {
    [[noreturn]] void Enter(KernelRuntime& runtime) noexcept {
        Diagnostics::Write("[zOS/Kernel] Permanent kernel runtime entered.\n");

        for (;;) {
            const Services::ServiceManagerError service_error = runtime.Services.Manager.Poll();
            if (service_error != Services::ServiceManagerError::Success)
                Diagnostics::Fatal("Service", Services::ServiceManager::Describe(service_error));
            __asm__ volatile("hlt");
        }
    }
}
