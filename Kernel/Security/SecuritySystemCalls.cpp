#include <Kernel/Security/SecuritySystemCalls.hpp>

#include <ABI/Security.hpp>
#include <ABI/SystemCalls.hpp>
#include <Kernel/Memory/UserCopy.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/SystemCalls/Dispatch.hpp>

namespace Zos::Kernel::Security::SystemCalls {
    Memory::Uint64 QueryProcessSecurity(::Zos::Kernel::SystemCalls::Context& context, Memory::Uint64 output, Memory::Uint64 size) noexcept {
        if (size != sizeof(ABI::SecuritySnapshot) || !context.CurrentProcess.SecurityToken().IsUserToken())
            return ABI::InvalidSystemCallResult;

        const ABI::SecuritySnapshot snapshot = context.CurrentProcess.SecurityToken().Snapshot();

        return Memory::CopyToUser(context.CurrentProcess, Memory::VirtualAddress(output), &snapshot, sizeof(snapshot)) == Memory::UserCopyError::Success
            ? 0 : ABI::InvalidSystemCallResult;
    }
}
