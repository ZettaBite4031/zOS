#pragma once

#include <Kernel/Support/Types.hpp>
#include <Kernel/Security/Policy.hpp>

namespace Zos::Kernel::Objects {
    using ObjectId = Uint64;

    enum class ObjectType : Uint32 {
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

    enum class ObjectState : Uint8 {
        Uninitialized, Owned, Published, Closing, Destroying, Destroyed,
    };

    class HandleTable;

    template<typename T>
    class ObjectReference;

    class Object {
    public:
        constexpr Object() noexcept = default;

        Object(const Object&) = delete;
        Object& operator=(const Object&) = delete;

        [[nodiscard]] bool IsObjectInitialized() const noexcept { return m_State == ObjectState::Owned || m_State == ObjectState::Published || m_State == ObjectState::Closing; }
        [[nodiscard]] ObjectType Type() const noexcept { return m_Type; }
        [[nodiscard]] ObjectId Id() const noexcept { return m_ObjectId; }
        [[nodiscard]] Uint64 ReferenceCount() const noexcept { return m_ReferenceCount; }

        [[nodiscard]] ObjectState LifecycleState() const noexcept { return m_State; }
        [[nodiscard]] bool CanPublish() const noexcept {
            return m_State == ObjectState::Owned || m_State == ObjectState::Published;
        }
        [[nodiscard]] bool HasOwner() const noexcept { return CanPublish(); }
        // Only the storage/subsystem owner may call this. No new raw or
        // handle publication after success; existing strong references drain.
        [[nodiscard]] bool ReleaseOwner() noexcept;

        [[nodiscard]] AccessMask ValidRights() const noexcept;
        [[nodiscard]] const Security::SecurityDescriptor& SecurityPolicy() const noexcept { return m_SecurityPolicy; }
        [[nodiscard]] bool SetSecurityPolicy(const Security::SecurityDescriptor& policy) noexcept;

    protected:
        // Without a finalizer the owner is intentionally permanent.
        // Finalizers run once, IF clear, must not block, free object storage,
        // or re-enter the object's public operations.
        using Finalizer = void(*)(Object&) noexcept;
        [[nodiscard]] bool InitializeObject(ObjectType type, Finalizer finalizer = nullptr) noexcept;
        // Execution-owned objects remain non-releasable until their owner
        // explicitly completes the separate resource teardown.
        [[nodiscard]] bool EnableOwnerRelease(Finalizer finalizer) noexcept;
        // Internal references may be acquired from an already-live operation,
        // including an existing handle to a closing object.
        [[nodiscard]] bool RetainReference() noexcept { return AddReference(true); }
        void DropReference() noexcept;
        [[nodiscard]] bool Pin(ObjectReference<Object>& output) noexcept;

    private:
        friend class HandleTable;

        template<typename T>
        friend class ObjectReference;

        [[nodiscard]] bool AddReference(bool existing = false) noexcept;
        [[nodiscard]] bool CanReleaseReference() const noexcept;
        [[nodiscard]] bool ReleaseReference() noexcept;
        void Finalize() noexcept;

        ObjectId m_ObjectId{};
        Uint64 m_ReferenceCount{};
        ObjectType m_Type{ ObjectType::Invalid };
        Security::SecurityDescriptor m_SecurityPolicy{};
        bool m_SecurityPolicyInstalled{};
        ObjectState m_State{ ObjectState::Uninitialized };
        Finalizer m_Finalizer{};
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

        // Duplicate a held reference rather than republishing a raw pointer.
        [[nodiscard]] bool Clone(ObjectReference& output) const noexcept {
            if (m_Object == nullptr || output.m_Object != nullptr) return false;
            if (!static_cast<Object&>(*m_Object).AddReference(true)) return false;
            output.m_Object = m_Object;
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

            T* object = m_Object;
            m_Object = nullptr;
            static_cast<Object&>(*object).DropReference();
        }

    private:
        friend class HandleTable;
        friend class Object;

        void Adopt(T& object) noexcept {
            m_Object = &object;
        }

        T* m_Object{};
    };
}
