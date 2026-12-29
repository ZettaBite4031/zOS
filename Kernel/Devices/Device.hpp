#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/Memory/Memory.hpp>
#include <Kernel/Devices/Interfaces.hpp>
#include <Kernel/Devices/Lifecycle.hpp>

namespace Zos::Kernel::Drivers { class DriverRegistry; }

namespace Zos::Kernel::Devices {
    class ResourceSession;

    class Device final : public Objects::Object {
    public:
        [[nodiscard]] bool Initialize(const ABI::PciDeviceInformation& information, Objects::ObjectId parent, Memory::PhysicalAddress configuration, Memory::PhysicalSpan ecam) noexcept {
            if (!InitializeObject(Objects::ObjectType::Device)) return false;
            m_Information = information;
            m_Information.ObjectId = Id();
            m_Parent = parent;
            m_Configuration = configuration;
            m_Ecam = ecam;
            return true;
        }

        [[nodiscard]] const ABI::PciDeviceInformation& Information() const noexcept { return m_Information; }
        [[nodiscard]] Objects::ObjectId Parent() const noexcept { return m_Parent; }
        [[nodiscard]] Memory::PhysicalAddress Configuration() const noexcept { return m_Configuration; }
        [[nodiscard]] Memory::PhysicalSpan Ecam() const noexcept { return m_Ecam; }
        [[nodiscard]] bool ResourcesReady() const noexcept { return m_Lifecycle.ResourcesReady(); }
        [[nodiscard]] DeviceState State() const noexcept { return m_Lifecycle.State(); }
        [[nodiscard]] DeviceFailure Failure() const noexcept { return m_Lifecycle.Failure(); }
        [[nodiscard]] bool HasResourceLease() const noexcept { return m_Lifecycle.HasLease(); }
        [[nodiscard]] const ABI::ResourceInformation& Resource(Uint32 index) const noexcept { return m_Resources[index]; }

        [[nodiscard]] bool SetResources(const ABI::ResourceInformation (&resources)[6]) noexcept {
            if (!IsObjectInitialized() || !m_Lifecycle.Prepare()) return false;
            for (Uint32 i = 0; i < 6; i++) m_Resources[i] = resources[i];
            return true;
        }

        [[nodiscard]] Objects::ObjectId Driver() const noexcept { return m_Driver; }
        [[nodiscard]] unsigned long long DriverContext() const noexcept { return m_DriverContext; }

        [[nodiscard]] InterfaceError QueryInterface(ABI::DeviceInterfaceType type, unsigned int version, const ABI::DeviceInterface*& result) const noexcept {
            result = nullptr;
            if (State() != DeviceState::Bound) return InterfaceError::NotBound;
            return FindInterface(m_Interfaces, type, version, result);
        }

    private:
        friend class Drivers::DriverRegistry;
        friend class ResourceSession;

        // Called during serialized boot, after the owning DriverImage validates the callbacks.
        [[nodiscard]] bool Bind(Objects::ObjectId driver, unsigned long long context, const ABI::DeviceInterfaceSet& interfaces) noexcept {
            if (!IsObjectInitialized() || m_Driver != 0 || driver == 0 || context == 0 ||
                !ValidateInterfaces(interfaces, [](ABI::DeviceDiagnosticQuery) noexcept { return true; }) ||
                !m_Lifecycle.Publish()) return false;
            m_Interfaces = interfaces;
            m_DriverContext = context;
            m_Driver = driver;
            return true;
        }

        ABI::PciDeviceInformation m_Information{};
        Objects::ObjectId m_Parent{};
        Memory::PhysicalAddress m_Configuration{};
        Memory::PhysicalSpan m_Ecam{};
        ABI::ResourceInformation m_Resources[6]{};
        DeviceLifecycle m_Lifecycle{};
        Objects::ObjectId m_Driver{};
        unsigned long long m_DriverContext{};
        ABI::DeviceInterfaceSet m_Interfaces{};
    };

    class DeviceManager final {
    public:
        inline static constexpr Uint32 MaximumDevices{ 256 };

        [[nodiscard]] Device* Add(const ABI::PciDeviceInformation& information, Objects::ObjectId parent, Memory::PhysicalAddress configuration, Memory::PhysicalSpan ecam) noexcept {
            if (m_Count == MaximumDevices || !m_Devices[m_Count].Initialize(information, parent, configuration, ecam)) return nullptr;
            return &m_Devices[m_Count++];
        }

        [[nodiscard]] Uint32 Count() const noexcept { return m_Count; }
        [[nodiscard]] Device& At(Uint32 index) noexcept { return m_Devices[index]; }
        [[nodiscard]] const Device& At(Uint32 index) const noexcept { return m_Devices[index]; }

        [[nodiscard]] const Device* Find(Objects::ObjectId id) const noexcept {
            for (Uint32 i = 0; i < m_Count; i++)
                if (m_Devices[i].Id() == id) return &m_Devices[i];
            return nullptr;
        }

        [[nodiscard]] InterfaceError QueryInterface(Objects::ObjectId id, ABI::DeviceInterfaceType type, unsigned int version, const ABI::DeviceInterface*& result) const noexcept {
            result = nullptr;
            const auto* device = Find(id);
            if (device == nullptr) return InterfaceError::DeviceNotFound;
            return device->QueryInterface(type, version, result);
        }

        [[nodiscard]] InterfaceError QueryDiagnostic(Objects::ObjectId id, ABI::DiagnosticInformation& result) const noexcept {
            result = {};
            const auto* device = Find(id);
            if (device == nullptr) return InterfaceError::DeviceNotFound;

            const ABI::DeviceInterface* interface{};
            const auto error = device->QueryInterface(ABI::DeviceInterfaceType::Diagnostic, ABI::DiagnosticInterfaceVersion, interface);
            if (error != InterfaceError::Success) return error;
            return Devices::QueryDiagnostic(*interface, id, device->DriverContext(), result);
        }

    private:
        Device m_Devices[MaximumDevices]{};
        Uint32 m_Count{};
    };
}
