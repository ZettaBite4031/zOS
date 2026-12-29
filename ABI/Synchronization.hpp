#pragma once

#include <ABI/SystemCalls.hpp>

namespace Zos::ABI {
    // Abandoned never grants mutex ownership or implies protected data is valid.
    enum class WaitStatus : SystemCallNumber {
        Satisfied = 0,
        Abandoned = 1,
        Cancelled = 2,
        Closed = 3,
        Failed = InvalidSystemCallResult,
    };
}
