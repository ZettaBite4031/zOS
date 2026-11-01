#include <Kernel/Objects/Object.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>

namespace Zos::Kernel::Objects {
    namespace {
        ObjectId g_NextObjectId{ 1 };
    }

    bool Object::InitializeObject(ObjectType type) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (m_ObjectInitialized || type == ObjectType::Invalid)
            return false;

        if (g_NextObjectId == 0)
            return false;

        const ObjectId id = g_NextObjectId++;

        m_ObjectId = id;
        m_ReferenceCount = 1;
        m_Type = type;
        m_ObjectInitialized = true;
        return true;
    }

    bool Object::AddReference() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_ObjectInitialized || m_ReferenceCount == 0 ||
            m_ReferenceCount == ~Memory::Uint64{ 0 })
            return false;

        ++m_ReferenceCount;
        return true;
    }

    bool Object::ReleaseReference() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        /*
         * Step 21 keeps one permanent owner reference on every object.
         * Reaping and final object destruction arrive later, so handle and
         * temporary references may only return the count to that owner.
         */
        if (!m_ObjectInitialized || m_ReferenceCount <= 1)
            return false;

        --m_ReferenceCount;
        return true;
    }

    bool Object::SetSecurityPolicy(const Security::SecurityDescriptor& policy) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_ObjectInitialized || m_SecurityPolicyInstalled || 
            m_ReferenceCount != 1 || !policy.Validate(ValidRights()))
            return false;

        m_SecurityPolicy = policy;
        m_SecurityPolicyInstalled = true;
        return true;
    }
}
