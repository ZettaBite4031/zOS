#include <Kernel/Memory/UserCopy.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Processes/Process.hpp>

namespace Zos::Kernel::Memory {
    namespace {
        inline constexpr Uint64 UserAddressLimit{ 0x0000800000000000ULL };

        [[nodiscard]] bool RangeValid(VirtualAddress base, Uint64 size) noexcept {
            if (base.IsNull() || size == 0 || !Architecture::AMD64::PageMap::IsCanonical(base) ||
                base.Value() >= UserAddressLimit) return false;
            if (size - 1 > MaximumValue - base.Value()) return false;

            const Uint64 last = base.Value() + size - 1;
            return last < UserAddressLimit && Architecture::AMD64::PageMap::IsCanonical(VirtualAddress(last));
        }
    }

    UserCopyError ValidateUserWrite(const Processes::Process& process, VirtualAddress destination, Uint64 size) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!process.IsInitialized() || !process.OwnsAddressSpace() || process.AddressSpace() == nullptr)
            return UserCopyError::InvalidDependency;

        if (!RangeValid(destination, size))
            return UserCopyError::InvalidRange;

        const Architecture::AMD64::PageMap& page_map = *process.AddressSpace();
        Uint64 current = destination.Value();
        Uint64 remaining = size;
        while (remaining != 0) {
            const VirtualAddress address{ current };
            const auto translation = page_map.Translate(address);
            if (!translation.Mapped) return UserCopyError::NotMapped;
            if (!HasAccess(translation.Options.Access, PageAccess::User | PageAccess::Write))
                return UserCopyError::AccessDenied;

            if (Layout::DirectMapAddress(translation.Physical).IsNull())
                return UserCopyError::DirectMapUnavailable;

            const Uint64 page_offset = current & (PageSize - 1);
            const Uint64 page_remaining = PageSize - page_offset;
            const Uint64 chunk = remaining < page_remaining ? remaining : page_remaining;

            current += chunk;
            remaining -= chunk;
        }

        return UserCopyError::Success;
    }

    UserCopyError CopyToUser(const Processes::Process& process, VirtualAddress destination, const void* source, Uint64 size) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (source == nullptr) return UserCopyError::InvalidDependency;

        const UserCopyError validation = ValidateUserWrite(process, destination, size);
        if (validation != UserCopyError::Success)
            return validation;

        const auto* source_bytes = static_cast<const Uint8*>(source);
        const Architecture::AMD64::PageMap& page_map = *process.AddressSpace();

        Uint64 current = destination.Value();
        Uint64 remaining = size;
        Uint64 source_offset{};

         while (remaining != 0) {
            const auto translation = page_map.Translate(VirtualAddress(current));
            const VirtualAddress direct = Layout::DirectMapAddress(translation.Physical);
            if (!translation.Mapped || !HasAccess(translation.Options.Access, PageAccess::User | PageAccess::Write) || direct.IsNull())
                return UserCopyError::DirectMapUnavailable;

            const Uint64 page_offset = current & (PageSize - 1);
            const Uint64 page_remaining = PageSize - page_offset;
            const Uint64 chunk = remaining < page_remaining ? remaining : page_remaining;
            auto* destination_bytes = reinterpret_cast<Uint8*>(direct.Value());

            for (Uint64 index = 0; index < chunk; ++index)
                destination_bytes[index] = source_bytes[source_offset + index];

            current += chunk;
            source_offset += chunk;
            remaining -= chunk;
        }

        return UserCopyError::Success;
    }

    const char* Describe(UserCopyError error) noexcept {
        switch (error) {
        case UserCopyError::Success: return "success";
        case UserCopyError::InvalidDependency: return "user copy dependency is invalid";
        case UserCopyError::InvalidRange: return "user copy range is invalid";
        case UserCopyError::NotMapped: return "user copy range contains an unmapped address";
        case UserCopyError::AccessDenied: return "user copy range is not writable user memory";
        case UserCopyError::DirectMapUnavailable: return "user copy physical backing is outside the direct map";
        default: return "unknown user copy error";
        }
    }
}