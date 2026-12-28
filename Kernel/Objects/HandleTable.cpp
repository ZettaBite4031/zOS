#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Objects {
    HandleError HandleTable::Initialize() noexcept {
        if (m_Initialized) return HandleError::AlreadyInitialized;

        for (auto& entry : m_Entries) {
            entry = {};
            entry.Generation = 1;
        }

        m_ActiveCount = 0;
        m_Initialized = true;
        return HandleError::Success;
    }

    HandleError HandleTable::Install(Object& object, AccessMask rights, Handle& output) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized) return HandleError::NotInitialized;
        if (output.IsValid()) return HandleError::OutputBusy;
        if (!object.CanPublish()) return HandleError::InvalidObject;
        if (rights == NoAccess || (rights & ~object.ValidRights()) != 0) return HandleError::InvalidRights;

        for (Uint32 slot = 0; slot < Capacity; ++slot) {
            Entry& entry = m_Entries[slot];
            if (entry.Occupied || entry.Generation == 0) continue;
            if (!object.AddReference())
                return HandleError::ReferenceOverflow;

            object.m_SecurityPolicyInstalled = true;
            object.m_State = ObjectState::Published;
            entry.ObjectPointer = &object;
            entry.Rights = rights;
            entry.Occupied = true;

            output = Handle::Encode(slot, entry.Generation);
            ++m_ActiveCount;
            return HandleError::Success;
        }

        return HandleError::TableFull;
    }

    HandleError HandleTable::Close(Handle handle) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized) return HandleError::NotInitialized;

        Entry* entry{};
        const HandleError resolve_error = Resolve(handle, entry);
        if (resolve_error != HandleError::Success)
            return resolve_error;

        if (m_ActiveCount == 0 || entry->ObjectPointer == nullptr)
            return HandleError::InvalidHandle;

        Object* object = entry->ObjectPointer;

        // Validate before mutation; withdraw the capability before dropping
        // its reference, because the final release can invoke a finalizer.
        if (!object->CanReleaseReference()) return HandleError::InvalidObject;

        entry->ObjectPointer = nullptr;
        entry->Rights = NoAccess;
        entry->Occupied = false;
        AdvanceGeneration(*entry);

        --m_ActiveCount;
        object->DropReference();
        return HandleError::Success;
    }

    HandleError HandleTable::CloseAll() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized) return HandleError::NotInitialized;
        if (!Validate()) return HandleError::InvalidObject;

        for (auto& entry : m_Entries) {
            if (!entry.Occupied) continue;

            Object* object = entry.ObjectPointer;
            if (object == nullptr || !object->CanReleaseReference())
                Diagnostics::Fatal("Handle", "validated table lost its reference");

            entry.ObjectPointer = nullptr;
            entry.Rights = NoAccess;
            entry.Occupied = false;
            AdvanceGeneration(entry);
            --m_ActiveCount;
            object->DropReference();
        }
        return HandleError::Success;
    }

    HandleError HandleTable::AcquireAny(Handle handle, AccessMask required_rights, ObjectReference<Object>& output) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized) return HandleError::NotInitialized;
        if (output) return HandleError::OutputBusy;

        Entry* entry{};
        const HandleError resolve_error = Resolve(handle, entry);
        if (resolve_error != HandleError::Success)
            return resolve_error;

        if (required_rights == NoAccess || (required_rights & ~entry->ObjectPointer->ValidRights()) != 0)
            return HandleError::InvalidRights;

        if (!GrantsAccess(entry->Rights, required_rights))
            return HandleError::AccessDenied;

        if (!entry->ObjectPointer->AddReference(true))
            return HandleError::ReferenceOverflow;

        output.Adopt(*entry->ObjectPointer);
        return HandleError::Success;
    }

    HandleError HandleTable::Resolve(Handle handle, Entry*& output) noexcept {
        const Entry* resolved{};
        const HandleError error = static_cast<const HandleTable*>(this)->Resolve(handle, resolved);
        output = const_cast<Entry*>(resolved);
        return error;
    }

    HandleError HandleTable::Resolve(Handle handle, const Entry*& output) const noexcept {
        output = nullptr;

        if (!m_Initialized) return HandleError::NotInitialized;
        if (!handle.IsValid() || handle.Slot() >= Capacity)
            return HandleError::InvalidHandle;

        const Entry& entry = m_Entries[handle.Slot()];
        if (!entry.Occupied || entry.ObjectPointer == nullptr ||
            entry.Generation != handle.Generation())
            return HandleError::InvalidHandle;

        output = &entry;
        return HandleError::Success;
    }

    void HandleTable::AdvanceGeneration(Entry& entry) noexcept {
        // Zero permanently retires an exhausted slot; stale values never recur.
        ++entry.Generation;
    }

    bool HandleTable::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized) return false;

        Uint32 occupied{};

        for (const auto& entry : m_Entries) {
            if (!entry.Occupied) {
                if (entry.ObjectPointer != nullptr || entry.Rights != NoAccess)
                    return false;

                continue;
            }

            ++occupied;
            if (entry.Generation == 0 || entry.ObjectPointer == nullptr || !entry.ObjectPointer->IsObjectInitialized() ||
                !entry.ObjectPointer->CanReleaseReference() || entry.Rights == NoAccess ||
                (entry.Rights & ~entry.ObjectPointer->ValidRights()) != 0)
                return false;
            Uint64 local_references{};
            for (const auto& alias : m_Entries)
                if (alias.Occupied && alias.ObjectPointer == entry.ObjectPointer) ++local_references;
            if (entry.ObjectPointer->ReferenceCount() < local_references + (entry.ObjectPointer->HasOwner() ? 1u : 0u))
                return false;
        }

        return occupied == m_ActiveCount;
    }

    const char* HandleTable::Describe(HandleError error) noexcept {
        switch (error) {
        case HandleError::Success: return "success";
        case HandleError::AlreadyInitialized: return "handle table is already initialized";
        case HandleError::NotInitialized: return "handle table is not initialized";
        case HandleError::InvalidHandle: return "handle is invalid or stale";
        case HandleError::InvalidObject: return "kernel object is invalid";
        case HandleError::InvalidRights: return "handle rights are invalid";
        case HandleError::TableFull: return "handle table is full";
        case HandleError::WrongType: return "handle refers to the wrong object type";
        case HandleError::AccessDenied: return "handle does not grant the required rights";
        case HandleError::OutputBusy: return "output already owns a handle or object reference";
        case HandleError::ReferenceOverflow: return "kernel object reference count overflowed";
        default: return "unknown handle error";
        }
    }
}
