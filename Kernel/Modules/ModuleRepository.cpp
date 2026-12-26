#include <Kernel/Modules/ModuleRepository.hpp>

namespace Zos::Kernel::Modules {
    namespace {
        [[nodiscard]] bool Equals(const char* left, const char* right) noexcept {
            if (left == nullptr || right == nullptr) return false;
            for (Memory::Uint64 i = 0; i < ABI::MaximumZdlNameBytes; i++) {
                if (left[i] != right[i]) return false;
                if (left[i] == '\0') return true;
            }
            return false;
        }
    }

    const ModuleImage* ModuleRepository::Find(const char* name) const noexcept {
        if (name == nullptr || m_Images == nullptr) return nullptr;
        for (Memory::Uint64 i = 0; i < m_Count; i++)
            if (Equals(m_Images[i].Name, name)) return &m_Images[i];
        return nullptr;
    }
}
