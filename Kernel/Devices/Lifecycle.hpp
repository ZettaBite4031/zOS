#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Devices {
    enum class DeviceState : Uint8 { Discovered, ResourcesReady, Binding, Bound, Failed };
    enum class DeviceFailure : Uint8 { None, AmbiguousDriver, DriverUnavailable, ResourceDiscovery,
        ResourceConflict, ResourceLease, AddRejected, ProbeRejected, InterfaceRejected };

    // Serialized by the device manager/registry. No transition out of Bound
    // until runtime detach and interface reference draining are implemented.
    class DeviceLifecycle final {
    public:
        [[nodiscard]] DeviceState State() const noexcept { return m_State; }
        [[nodiscard]] DeviceFailure Failure() const noexcept { return m_Failure; }
        [[nodiscard]] bool ResourcesReady() const noexcept { return m_State == DeviceState::ResourcesReady ||
            m_State == DeviceState::Binding || m_State == DeviceState::Bound; }
        [[nodiscard]] bool HasLease() const noexcept { return m_Lease != nullptr; }

        [[nodiscard]] bool Prepare() noexcept {
            if (m_State != DeviceState::Discovered) return false;
            m_State = DeviceState::ResourcesReady;
            return true;
        }
        [[nodiscard]] bool BeginBinding() noexcept {
            if (m_State != DeviceState::ResourcesReady || HasLease()) return false;
            m_State = DeviceState::Binding;
            return true;
        }
        [[nodiscard]] bool Claim(const void* lease) noexcept {
            if ((m_State != DeviceState::ResourcesReady && m_State != DeviceState::Binding) ||
                lease == nullptr || HasLease()) return false;
            m_Lease = lease;
            return true;
        }
        [[nodiscard]] bool Release(const void* lease) noexcept {
            if (m_State == DeviceState::Bound || !HasLease() || m_Lease != lease) return false;
            m_Lease = nullptr;
            return true;
        }
        [[nodiscard]] bool Publish() noexcept {
            if (m_State != DeviceState::Binding || !HasLease()) return false;
            m_State = DeviceState::Bound;
            return true;
        }
        [[nodiscard]] bool Fail(DeviceFailure reason) noexcept {
            if (m_State == DeviceState::Bound || m_State == DeviceState::Failed || HasLease() ||
                reason == DeviceFailure::None) return false;
            m_State = DeviceState::Failed;
            m_Failure = reason;
            return true;
        }

    private:
        DeviceState m_State{DeviceState::Discovered};
        DeviceFailure m_Failure{DeviceFailure::None};
        const void* m_Lease{};
    };
}
