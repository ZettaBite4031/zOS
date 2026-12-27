#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Objects/Object.hpp>

namespace Zos::Kernel::Devices {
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
        [[nodiscard]] bool ResourcesReady() const noexcept { return m_ResourcesReady; }
        [[nodiscard]] const ABI::ResourceInformation& Resource(Memory::Uint32 index) const noexcept { return m_Resources[index]; }

        [[nodiscard]] bool SetResources(const ABI::ResourceInformation (&resources)[6]) noexcept {
            if (!IsObjectInitialized() || m_ResourcesReady || m_Driver != 0) return false;
            for (Memory::Uint32 i = 0; i < 6; i++) m_Resources[i] = resources[i];
            m_ResourcesReady = true;
            return true;
        }

        [[nodiscard]] Objects::ObjectId Driver() const noexcept { return m_Driver; }
        [[nodiscard]] unsigned long long DriverContext() const noexcept { return m_DriverContext; }

        [[nodiscard]] bool Bind(Objects::ObjectId driver, unsigned long long context) noexcept {
            if (!IsObjectInitialized() || m_Driver != 0 || driver == 0) return false;
            m_Driver = driver;
            m_DriverContext = context;
            return true;
        }

    private:
        ABI::PciDeviceInformation m_Information{};
        Objects::ObjectId m_Parent{};
        Memory::PhysicalAddress m_Configuration{};
        Memory::PhysicalSpan m_Ecam{};
        ABI::ResourceInformation m_Resources[6]{};
        bool m_ResourcesReady{};
        Objects::ObjectId m_Driver{};
        unsigned long long m_DriverContext{};
    };

    class DeviceManager final {
    public:
        inline static constexpr Memory::Uint32 MaximumDevices{ 256 };

        [[nodiscard]] Device* Add(const ABI::PciDeviceInformation& information, Objects::ObjectId parent, Memory::PhysicalAddress configuration, Memory::PhysicalSpan ecam) noexcept {
            if (m_Count == MaximumDevices || !m_Devices[m_Count].Initialize(information, parent, configuration, ecam)) return nullptr;
            return &m_Devices[m_Count++];
        }

        [[nodiscard]] Memory::Uint32 Count() const noexcept { return m_Count; }
        [[nodiscard]] Device& At(Memory::Uint32 index) noexcept { return m_Devices[index]; }
        [[nodiscard]] const Device& At(Memory::Uint32 index) const noexcept { return m_Devices[index]; }

    private:
        Device m_Devices[MaximumDevices]{};
        Memory::Uint32 m_Count{};
    };
}
