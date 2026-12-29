#include <Kernel/Objects/Object.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Objects {
    namespace {
        ObjectId g_NextObjectId{ 1 };
    }

    bool Object::InitializeObject(ObjectType type, Finalizer finalizer) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (m_State != ObjectState::Uninitialized || type == ObjectType::Invalid || type > ObjectType::Driver)
            return false;

        if (g_NextObjectId == 0)
            return false;

        const ObjectId id = g_NextObjectId++;

        m_ObjectId = id;
        m_ReferenceCount = 1;
        m_Type = type;
        m_Finalizer = finalizer;
        m_State = ObjectState::Owned;
        return true;
    }

    bool Object::AddReference(bool existing) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if ((!CanPublish() && !(existing && m_State == ObjectState::Closing)) ||
            m_ReferenceCount == 0 || m_ReferenceCount == ~Uint64{ 0 }) return false;
        ++m_ReferenceCount;
        return true;
    }

    bool Object::Pin(ObjectReference<Object>& output) noexcept {
        if (output || !AddReference(true)) return false;
        output.Adopt(*this);
        return true;
    }

    bool Object::CanReleaseReference() const noexcept {
        return IsObjectInitialized() && m_ReferenceCount > (HasOwner() ? 1u : 0u);
    }

    bool Object::ReleaseReference() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!CanReleaseReference()) return false;
        --m_ReferenceCount;
        if (m_ReferenceCount == 0) Finalize();
        return true;
    }

    void Object::DropReference() noexcept {
        if (!ReleaseReference()) Diagnostics::Fatal("Object", "invalid strong reference release");
    }

    bool Object::EnableOwnerRelease(Finalizer finalizer) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!HasOwner() || m_Finalizer != nullptr || finalizer == nullptr) return false;
        m_Finalizer = finalizer;
        return true;
    }

    bool Object::ReleaseOwner() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!HasOwner() || m_Finalizer == nullptr || m_ReferenceCount == 0) return false;
        m_State = ObjectState::Closing;
        --m_ReferenceCount;
        if (m_ReferenceCount == 0) Finalize();
        return true;
    }

    void Object::Finalize() noexcept {
        if (m_State != ObjectState::Closing || m_ReferenceCount != 0 || m_Finalizer == nullptr)
            Diagnostics::Fatal("Object", "invalid final destruction transition");
        m_State = ObjectState::Destroying;
        const auto finalize = m_Finalizer;
        m_Finalizer = nullptr;
        finalize(*this);
        m_State = ObjectState::Destroyed;
    }

    bool Object::SetSecurityPolicy(const Security::SecurityDescriptor& policy) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (m_State != ObjectState::Owned || m_SecurityPolicyInstalled ||
            m_ReferenceCount != 1 || !policy.Validate(ValidRights()))
            return false;

        m_SecurityPolicy = policy;
        m_SecurityPolicyInstalled = true;
        return true;
    }
}
