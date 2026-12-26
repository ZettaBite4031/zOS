#pragma once

#include <ABI/Modules.hpp>
#include <Kernel/Executables/ExecutableImageView.hpp>

namespace Zos::Kernel::Modules {
    struct ModuleImage final {
        const char* Name{};
        ABI::ModuleVersion Version{};
        Executables::ExecutableImageView Image{};
    };

    class ModuleRepository final {
    public:
        constexpr ModuleRepository() noexcept = default;
        constexpr ModuleRepository(const ModuleImage* images, Memory::Uint64 count) noexcept
            : m_Images(images), m_Count(count) {}

        [[nodiscard]] const ModuleImage* Find(const char* name) const noexcept;
        [[nodiscard]] constexpr Memory::Uint64 Count() const noexcept { return m_Count; }

    private:
        const ModuleImage* m_Images{};
        Memory::Uint64 m_Count{};
    };
}
