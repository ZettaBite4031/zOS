#pragma once

#include <Boot/Protocol.hpp>

namespace Zos::Boot {
    inline constexpr Uint64 BootPackageSignature{ MakeSignature('z', 'O', 'S', 'B', 'P', 'K', 'G', '\0') };
    inline constexpr Uint32 BootPackageVersion{ 1 };
    inline constexpr Uint64 BootPackageHeaderSize{ 40 };
    inline constexpr Uint64 BootPackageEntrySize{ 64 };
    inline constexpr Uint64 BootPackageAlignment{ 16 };
    inline constexpr Uint64 MaximumBootPackageBytes{ 16 * 1024 * 1024 };
    inline constexpr Uint32 MaximumBootModules{ 64 };
    inline constexpr Uint64 MaximumBootModuleNameBytes{ 32 };

    enum class BootModuleKind : Uint32 {
        Driver = 1,
    };

    struct BootModuleImage final {
        const Uint8* Data{};
        Uint64 Size{};
    };

    // Borrorwed, immutable package bytes. Reset the view before releasing storage.
    class BootPackage final {
    public:
        [[nodiscard]] bool Initialize(const Uint8* data, Uint64 size) noexcept {
            if (m_Data != nullptr || data == nullptr || size < BootPackageHeaderSize || size > MaximumBootPackageBytes)
                return false;
            if (Read64(data) != BootPackageSignature || Read32(data + 8) != BootPackageVersion ||
                Read32(data + 12) != BootPackageHeaderSize || Read64(data + 16) != size ||
                Read32(data + 28) != BootPackageEntrySize || Read64(data + 32) != BootPackageHeaderSize)
                return false;

            const Uint32 count = Read32(data + 24);
            if (count > MaximumBootModules || count > (size - BootPackageHeaderSize) / BootPackageEntrySize)
                return false;

            Uint64 end = BootPackageHeaderSize + count * BootPackageEntrySize;
            for (Uint32 i = 0; i < count; i++) {
                const auto* entry = Entry(data, i);
                const Uint64 offset = Read64(entry + 40);
                const Uint64 length = Read64(entry + 48);
                if (!ValidName(entry) || Read32(entry + 32) != static_cast<Uint32>(BootModuleKind::Driver) ||
                    Read32(entry + 36) != 0 || Read64(entry + 56) != 0 || length == 0 ||
                    offset != ((end + BootPackageAlignment - 1) & ~(BootPackageAlignment - 1)) ||
                    offset > size || length > size - offset) return false;
                for (Uint64 padding = end; padding < offset; padding++) 
                    if (data[padding] != 0) return false;
                for (Uint64 previous = 0; previous < i; previous++) 
                    if (EqualName(entry, Entry(data, previous))) return false;

                end = offset + length;
            }

            if (end != size) return false;
            m_Data = data;
            m_Count = count;
            return true;
        }

        [[nodiscard]] BootModuleImage Find(const char* name, BootModuleKind kind) const noexcept {
            if (m_Data == nullptr || name == nullptr) return {};
            for (Uint32 i = 0; i < m_Count; i++) {
                const auto* entry = Entry(m_Data, i);
                if (Read32(entry + 32) != static_cast<Uint32>(kind)) continue;
                for (Uint64 j = 0; j < MaximumBootModuleNameBytes; j++) {
                    if (entry[j] != static_cast<Uint8>(name[j])) break;
                    if (entry[j] == 0) return { m_Data + Read64(entry + 40), Read64(entry + 48) };
                }
            }

            return {};
        }

        [[nodiscard]] const char* Name(Uint32 index) const noexcept {
            if (m_Data == nullptr || index >= m_Count) return nullptr;
            return reinterpret_cast<const char*>(Entry(m_Data, index));
        }

        [[nodiscard]] BootModuleImage Image(Uint32 index) const noexcept {
            if (m_Data == nullptr || index >= m_Count) return {};
            const auto* entry = Entry(m_Data, index);
            return { m_Data + Read64(entry + 40), Read64(entry + 48) };
        }

        [[nodiscard]] Uint32 Count() const noexcept { return m_Count; }
        void Reset() noexcept { m_Data = nullptr; m_Count = 0; }

    private:
        [[nodiscard]] static Uint32 Read32(const Uint8* bytes) noexcept {
            Uint32 value = 0;
            for (Uint32 i = 0; i < 4; i++) value |= static_cast<Uint32>(bytes[i]) << (i * 8);
            return value;
        }

        [[nodiscard]] static Uint64 Read64(const Uint8* bytes) noexcept {
            Uint64 value = 0;
            for (Uint32 i = 0; i < 8; i++) value |= static_cast<Uint64>(bytes[i]) << (i * 8);
            return value;
        }

        [[nodiscard]] static const Uint8* Entry(const Uint8* data, Uint32 index) noexcept {
            return data + BootPackageHeaderSize + index * BootPackageEntrySize;
        }

        [[nodiscard]] static bool ValidName(const Uint8* name) noexcept {
            bool terminated = false;
            for (Uint64 i = 0; i < MaximumBootModuleNameBytes; i++) {
                const Uint8 value = name[i];
                if (value == 0) { terminated = true; continue; }
                if (terminated || !((value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
                    (value >= '0' && value <= '9') || value == '_' || value == '-' || value == '.'))
                    return false;   
            }
            return terminated && name[0] != 0 && name[0] != '.';
        }

        [[nodiscard]] static bool EqualName(const Uint8* left, const Uint8* right) noexcept {
            for (Uint64 i = 0; i < MaximumBootModuleNameBytes; i++) {
                const auto fold = [](Uint8 value) noexcept -> Uint8 {
                    return value >= 'A' && value <= 'Z' ? static_cast<Uint8>(value + ('a' - 'A')) : value;
                };
                if (fold(left[i]) != fold(right[i])) return false;
                if (left[i] == 0) return true;
            }
            return false;
        }

        const Uint8* m_Data{};
        Uint32 m_Count{};
    };
}