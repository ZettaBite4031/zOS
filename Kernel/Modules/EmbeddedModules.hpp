#pragma once

#include <Kernel/Modules/ModuleRepository.hpp>

namespace Zos::Kernel::Modules {
    [[nodiscard]] const ModuleRepository& EmbeddedModuleRepository() noexcept;
}
