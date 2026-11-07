#pragma once

#include <User/Runtime/Handles.hpp>
#include <ABI/Synchronization.hpp>

namespace Zos::User::Runtime {
    [[nodiscard]] ABI::WaitStatus WaitForObjectStatus(Handle handle) noexcept;

    // Compatibility convenience: abandoned and failed waits both return false.
    [[nodiscard]] bool WaitForObject(Handle handle) noexcept;

    [[nodiscard]] bool SignalEvent(Handle event) noexcept;

    [[nodiscard]] bool ResetEvent(Handle event) noexcept;

    [[nodiscard]] bool ReleaseSemaphore(Handle semaphore, unsigned long long count = 1) noexcept;

    [[nodiscard]] bool ReleaseMutex(Handle mutex) noexcept;
}
