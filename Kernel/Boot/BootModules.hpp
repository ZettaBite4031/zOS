#pragma once

#include <Kernel/Boot/Context.hpp>
#include <Kernel/Memory/State.hpp>
#include <Kernel/Modules/DriverManager.hpp>

namespace Zos::Kernel::Boot {
    void InitializeModules(Context& context, Memory::State& memory, Modules::DriverManager& drivers) noexcept;
}
