#include <Kernel/Objects/Object.hpp>

#include <Kernel/IPC/Port.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Scheduling/Thread.hpp>
#include <Kernel/Synchronization/Rights.hpp>

namespace Zos::Kernel::Objects {
    AccessMask Object::ValidRights() const noexcept {
        using namespace Synchronization;
        switch (Type()) {
        case ObjectType::Process: return Processes::ProcessQuery;
        case ObjectType::Thread: return Scheduling::ThreadQuery;
        case ObjectType::Event: return WaitRight | EventSignalRight | EventResetRight;
        case ObjectType::Semaphore: return WaitRight | SemaphoreReleaseRight;
        case ObjectType::Mutex: return WaitRight | MutexReleaseRight;
        case ObjectType::Timer: return WaitRight | TimerArmRight;
        case ObjectType::Section: return Memory::SectionMapRead | Memory::SectionMapWrite | Memory::SectionMapExecute | Memory::SectionQuery;
        case ObjectType::Port: return IPC::PortSend | IPC::PortReceive | IPC::PortQuery;
        default: return NoAccess;
        }
    }
}
