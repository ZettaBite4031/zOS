#include <Kernel/Memory/MemorySystemCalls.hpp>

#include <ABI/Memory.hpp>
#include <ABI/SystemCalls.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/SystemCalls/Dispatch.hpp>

namespace Zos::Kernel::Memory::SystemCalls {
    namespace {
        [[nodiscard]] bool DecodeProtection(Uint64 raw, PageAccess& protection, Objects::AccessMask& required_rights) noexcept {
            switch (static_cast<ABI::MemoryProtection>(raw)) {
            case ABI::MemoryProtection::Read:
                protection = PageAccess::Read;
                required_rights = SectionMapRead;
                return true;
            case ABI::MemoryProtection::ReadWrite:
                protection = PageAccess::Read | PageAccess::Write;
                required_rights = SectionMapRead | SectionMapWrite;
                return true;
            case ABI::MemoryProtection::ReadExecute:
                protection = PageAccess::Read | PageAccess::Execute;
                required_rights = SectionMapRead | SectionMapExecute;
                return true;
            default : return false;
            }
        }
    }

    Uint64 MapSection(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 section_page_offset, Uint64 page_count, Uint64 raw_protection) noexcept {
        PageAccess protection{};
        Objects::AccessMask required_rights{};
        if (!DecodeProtection(raw_protection, protection, required_rights))
            return ABI::InvalidMappingAddress;

        Objects::ObjectReference<Section> section{};
        const Objects::HandleError handle_error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), required_rights, section);
        if (handle_error != Objects::HandleError::Success)
            return ABI::InvalidMappingAddress;

        VirtualAddress base{};
        const UserMappingError mapping_error = context.CurrentProcess.Mappings().MapSection(*section, section_page_offset, page_count, protection, base);
        return mapping_error == UserMappingError::Success ? base.Value() : ABI::InvalidMappingAddress;
    }

    Uint64 UnmapView(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_base) noexcept {
        const UserMappingError error = context.CurrentProcess.Mappings().UnmapView(VirtualAddress(raw_base));
        return error == UserMappingError::Success ? 0 : ABI::InvalidSystemCallResult;
    }
}
