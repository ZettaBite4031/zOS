#include <Kernel/IPC/IpcSelfTest.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Kernel.hpp>

namespace Zos::Kernel::IPC::SelfTest {
    void VerifyFoundation(KernelRuntime& runtime) noexcept {
        Port port{};

        if (port.Initialize() != PortError::Success)
            Diagnostics::Fatal("IPC", "port self-test initialization failed");

        for (Memory::Uint64 index = 0; index < Port::Capacity; ++index) {
            if (port.Send(runtime.Processes.KernelProcess, 0x1000 + index, index, index + 1, index + 2, index + 3, runtime.Scheduling.BootstrapScheduler) != PortError::Success)
                Diagnostics::Fatal("IPC", "port FIFO fill failed");
        }

        if (port.MessageCount() != Port::Capacity ||
            port.Send(runtime.Processes.KernelProcess, 0xFFFF, 0, 0, 0, 0, runtime.Scheduling.BootstrapScheduler) != PortError::QueueFull)
            Diagnostics::Fatal("IPC", "port bounded queue behavior failed");

        for (Memory::Uint64 index = 0; index < Port::Capacity; ++index) {
            ABI::IpcMessage message{};

            if (port.Receive(runtime.Scheduling.BootstrapScheduler, message) != PortError::Success ||
                message.SenderProcessId != runtime.Processes.KernelProcess.Id() ||
                message.SenderInstanceId != runtime.Processes.KernelProcess.SecurityToken().InstanceId() ||
                message.SenderPrincipalKind != Security::PrincipalKind::Kernel || message.Type != 0x1000 + index || message.Data[0] != index ||
                message.Data[1] != index + 1 || message.Data[2] != index + 2 || message.Data[3] != index + 3)
                Diagnostics::Fatal("IPC", "port FIFO ordering failed");
        }

        if (port.MessageCount() != 0 || port.ReceiverCount() != 0 || !port.Validate())
            Diagnostics::Fatal("IPC", "port self-test final state is invalid");

        ABI::IpcMessage empty_probe{};
        if (port.TryReceive(empty_probe) != PortError::QueueEmpty)
            Diagnostics::Fatal("IPC", "empty nonblocking port receive did not report QueueEmpty");

        Diagnostics::Write("[zOS/IPC] Port queue foundation verified.\n");
        Diagnostics::Write("[zOS/IPC] FIFO message ordering verified.\n");
        Diagnostics::Write("[zOS/IPC] Bounded queue behavior verified.\n");
    }
}
