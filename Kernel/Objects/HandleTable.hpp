#pragma once

#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/Objects/ObjectSelfTest.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

namespace Zos::Kernel::Security { class CapabilityAccess; }

namespace Zos::Kernel::Objects {
    enum class HandleError : Uint32 {
        Success,
        AlreadyInitialized,
        NotInitialized,
        InvalidHandle,
        InvalidObject,
        InvalidRights,
        TableFull,
        WrongType,
        AccessDenied,
        OutputBusy,
        ReferenceOverflow,
    };

    class HandleTable final {
    public:
        inline static constexpr Uint32 Capacity{ 64 };

        constexpr HandleTable() noexcept = default;

        HandleTable(const HandleTable&) = delete;
        HandleTable& operator=(const HandleTable&) = delete;

        [[nodiscard]] HandleError Initialize() noexcept;

        [[nodiscard]] HandleError Close(Handle handle) noexcept;

        [[nodiscard]] HandleError CloseAll() noexcept;

        template<typename T>
        [[nodiscard]] HandleError Acquire(Handle handle, AccessMask required_rights, ObjectReference<T>& output) noexcept {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            if (!m_Initialized) return HandleError::NotInitialized;
            if (output) return HandleError::OutputBusy;

            Entry* entry{};
            const HandleError resolve_error = Resolve(handle, entry);
            if (resolve_error != HandleError::Success)
                return resolve_error;

            if (entry->ObjectPointer->Type() != T::ObjectKind)
                return HandleError::WrongType;

            if (required_rights == NoAccess || (required_rights & ~entry->ObjectPointer->ValidRights()) != 0)
                return HandleError::InvalidRights;

            if (!GrantsAccess(entry->Rights, required_rights))
                return HandleError::AccessDenied;

            if (!entry->ObjectPointer->AddReference(true))
                return HandleError::ReferenceOverflow;

            output.Adopt(*static_cast<T*>(entry->ObjectPointer));
            return HandleError::Success;
        }

        [[nodiscard]] HandleError AcquireAny(Handle handle, AccessMask required_rights, ObjectReference<Object>& output) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint32 ActiveCount() const noexcept { return m_ActiveCount; }

        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] static const char* Describe(HandleError error) noexcept;

    private:
        friend class ::Zos::Kernel::Security::CapabilityAccess;
        friend void SelfTest::VerifyLifecycle() noexcept;
        friend void SelfTest::VerifyFoundation(Processes::Process& subject) noexcept;

        [[nodiscard]] HandleError Install(Object& object, AccessMask rights, Handle& output) noexcept;

        struct Entry final {
            Object* ObjectPointer{};
            AccessMask Rights{};
            Uint32 Generation{ 1 };
            bool Occupied{};
        };

        [[nodiscard]] HandleError Resolve(Handle handle, Entry*& output) noexcept;
        [[nodiscard]] HandleError Resolve(Handle handle, const Entry*& output) const noexcept;

        static void AdvanceGeneration(Entry& entry) noexcept;

        Entry m_Entries[Capacity]{};
        Uint32 m_ActiveCount{};
        bool m_Initialized{};
    };
}
