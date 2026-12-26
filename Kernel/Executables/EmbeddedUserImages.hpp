#pragma once

#include <Kernel/Executables/ExecutableImageView.hpp>

namespace Zos::Kernel::Executables {
    using EmbeddedImage = ExecutableImageView;

    [[nodiscard]] EmbeddedImage FirstUserProgramImage() noexcept;

    [[nodiscard]] EmbeddedImage CityExitImage() noexcept;
    [[nodiscard]] EmbeddedImage CityFaultImage() noexcept;
    [[nodiscard]] EmbeddedImage CitySurvivorImage() noexcept;

    [[nodiscard]] EmbeddedImage ObjectTestImage() noexcept;
    [[nodiscard]] EmbeddedImage WaitTestImage() noexcept;
    [[nodiscard]] EmbeddedImage SectionTestImage() noexcept;
    [[nodiscard]] EmbeddedImage IPCTestImage() noexcept;

    [[nodiscard]] EmbeddedImage SystemServiceImage() noexcept;
    [[nodiscard]] EmbeddedImage ServiceClientImage() noexcept;
    [[nodiscard]] EmbeddedImage SecurityProbeImage() noexcept;

    [[nodiscard]] EmbeddedImage ModuleTestImage() noexcept;
    [[nodiscard]] EmbeddedImage ModuleRollbackTestImage() noexcept;
}
