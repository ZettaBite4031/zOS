#pragma once

#include <Kernel/Memory/Memory.hpp>
#include <Kernel/Security/Policy.hpp>

namespace Zos::Kernel::Objects {
    using ObjectId = Memory::Uint64;

    enum class ObjectType : Memory::Uint32 {
        Invalid,
        Process,
        Thread,
        Event,
        Semaphore,
        Mutex,
        Timer,
        Section,
        Port,
        Device,
        Driver,
    };

    class HandleTable;

    template<typename T>
    class ObjectReference;

    class Object {
    public:
        constexpr Object() noexcept = default;

        Object(const Object&) = delete;
        Object& operator=(const Object&) = delete;

        [[nodiscard]] bool IsObjectInitialized() const noexcept { return m_ObjectInitialized; }
        [[nodiscard]] ObjectType Type() const noexcept { return m_Type; }
        [[nodiscard]] ObjectId Id() const noexcept { return m_ObjectId; }
        [[nodiscard]] Memory::Uint64 ReferenceCount() const noexcept { return m_ReferenceCount; }

        [[nodiscard]] AccessMask ValidRights() const noexcept;
        [[nodiscard]] const Security::SecurityDescriptor& SecurityPolicy() const noexcept { return m_SecurityPolicy; }
        [[nodiscard]] bool SetSecurityPolicy(const Security::SecurityDescriptor& policy) noexcept;

    protected:
        [[nodiscard]] bool InitializeObject(ObjectType type) noexcept;

    private:
        friend class HandleTable;

        template<typename T>
        friend class ObjectReference;

        [[nodiscard]] bool AddReference() noexcept;
        [[nodiscard]] bool ReleaseReference() noexcept;

        ObjectId m_ObjectId{};
        Memory::Uint64 m_ReferenceCount{};
        ObjectType m_Type{ ObjectType::Invalid };
        Security::SecurityDescriptor m_SecurityPolicy{};
        bool m_SecurityPolicyInstalled{};
        bool m_ObjectInitialized{};
    };

    template<typename T>
    class ObjectReference final {
    public:
        constexpr ObjectReference() noexcept = default;

        ObjectReference(const ObjectReference&) = delete;
        ObjectReference& operator=(const ObjectReference&) = delete;

        [[nodiscard]] static bool Acquire(T& object, ObjectReference& output) noexcept {
            if (output.m_Object != nullptr) return false;
            Object& base = static_cast<Object&>(object);
            if (!base.AddReference()) return false;
            output.m_Object = &object;
            return true;
        }

        ObjectReference(ObjectReference&& other) noexcept
            : m_Object(other.m_Object) {
            other.m_Object = nullptr;
        }

        ObjectReference& operator=(ObjectReference&& other) noexcept {
            if (this == &other)
                return *this;

            Reset();
            m_Object = other.m_Object;
            other.m_Object = nullptr;
            return *this;
        }

        ~ObjectReference() {
            Reset();
        }

        [[nodiscard]] T* Get() noexcept { return m_Object; }
        [[nodiscard]] const T* Get() const noexcept { return m_Object; }

        [[nodiscard]] T* operator->() noexcept { return m_Object; }
        [[nodiscard]] const T* operator->() const noexcept { return m_Object; }

        [[nodiscard]] T& operator*() noexcept { return *m_Object; }
        [[nodiscard]] const T& operator*() const noexcept { return *m_Object; }

        [[nodiscard]] explicit operator bool() const noexcept {
            return m_Object != nullptr;
        }

        void Reset() noexcept {
            if (m_Object == nullptr)
                return;

            (void)m_Object->ReleaseReference();
            m_Object = nullptr;
        }

    private:
        friend class HandleTable;

        void Adopt(T& object) noexcept {
            m_Object = &object;
        }

        T* m_Object{};
    };
}
