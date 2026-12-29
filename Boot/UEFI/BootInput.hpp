#pragma once

#include <Boot/UEFI/TextWriter.hpp>
#include <Boot/UEFI/KernelLoadPlan.hpp>
#include <Boot/UEFI/BootPackageReader.hpp>

namespace Zos::Boot {
    // Owns temporary file/protocol state and the authenticated package pages.
    class BootInput final {
    public:
        BootInput(UEFI::BootServices& services, UEFI::Handle image, TextWriter& output) noexcept
            : m_BootServices(&services), m_ImageHandle(image), m_Output(output) {}
        ~BootInput() {
            CloseBootInputResources();
            if (m_BootModuleStorage.Size != 0) {
                const auto status = m_BootServices->FreePages(m_BootModuleStorage.Base, m_BootModuleStorage.Size / BootPageSize);
                if (UEFI::IsError(status)) m_Output.ReportFailure("release boot package", status);
            }
        }
        BootInput(const BootInput&) = delete;
        BootInput& operator=(const BootInput&) = delete;

        UEFI::Status Read() noexcept {
            if (m_ReadStarted) return UEFI::InvalidParameter;
            m_ReadStarted = true;
            auto status = OpenBootVolume();
            if (UEFI::IsError(status)) return status;
            status = OpenKernelFile();
            if (UEFI::IsError(status)) return status;
            return ReadKernelImage();
        }
        UEFI::Status ReadPackage() noexcept {
            if (m_RootDirectory == nullptr) return UEFI::InvalidParameter;
            const auto status = UEFI::ReadBootPackage(*m_BootServices, *m_RootDirectory, m_BootModuleStorage, m_BootModulePackageSize, m_PackageFile);
            if (UEFI::IsError(status)) return m_Output.ReportFailure("read and verify boot module package", status);
            m_Output.WriteLine("[zOS/Boot] Boot module package authenticated and loaded.");
            return status;
        }
        const void* Data() const noexcept { return m_KernelImage; }
        Uint64 Size() const noexcept { return m_KernelImageSize; }
        PhysicalRange PackageStorage() const noexcept { return m_BootModuleStorage; }
        Uint64 PackageSize() const noexcept { return m_BootModulePackageSize; }

        UEFI::Status CloseBootInputResources() noexcept {
            UEFI::Status result = UEFI::Success;
            const auto record = [&](UEFI::Status status, const char* operation) noexcept {
                if (UEFI::IsError(status)) {
                    m_Output.ReportFailure(operation, status);
                    if (!UEFI::IsError(result)) result = status;
                }
                return !UEFI::IsError(status);
            };
            const auto close = [&](UEFI::FileProtocol*& file, const char* operation) noexcept {
                if (file != nullptr && record(file->Close != nullptr ? file->Close(file) : UEFI::Unsupported, operation))
                    file = nullptr;
            };
            const auto free = [&](void*& pool, const char* operation) noexcept {
                if (pool != nullptr && record(m_BootServices->FreePool(pool), operation)) pool = nullptr;
            };
            close(m_PackageFile, "close the boot package file");
            close(m_KernelFile, "close the kernel file");
            // Do not close the parent volume while a child remains open.
            if (m_KernelFile == nullptr && m_PackageFile == nullptr) close(m_RootDirectory, "close the boot volume");
            free(m_KernelImage, "release the temporary kernel file buffer");
            free(m_FileInformationBuffer, "release kernel file information");
            if (m_RootDirectory == nullptr && m_FileSystemProtocolOpen &&
                record(m_BootServices->CloseProtocol(m_BootDeviceHandle, &UEFI::SimpleFileSystemProtocolGuid, m_ImageHandle, nullptr),
                       "close Simple File System Protocol")) m_FileSystemProtocolOpen = false;
            if (!m_FileSystemProtocolOpen && m_LoadedImageProtocolOpen &&
                record(m_BootServices->CloseProtocol(m_ImageHandle, &UEFI::LoadedImageProtocolGuid, m_ImageHandle, nullptr),
                       "close Loaded Image Protocol")) m_LoadedImageProtocolOpen = false;
            return result;
        }

    private:
        UEFI::Status OpenBootVolume() noexcept {
            UEFI::Status status = m_BootServices->OpenProtocol(m_ImageHandle, &UEFI::LoadedImageProtocolGuid, reinterpret_cast<void**>(&m_LoadedImage), m_ImageHandle, nullptr, UEFI::OpenProtocolGetProtocol);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("open Load Image Protocol", status);

            m_LoadedImageProtocolOpen = true;

            if (m_LoadedImage == nullptr || m_LoadedImage->DeviceHandle == nullptr)
                return m_Output.ReportFailure("resolve loader device handle", UEFI::NotFound);

            m_BootDeviceHandle = m_LoadedImage->DeviceHandle;

            status = m_BootServices->OpenProtocol(m_BootDeviceHandle, &UEFI::SimpleFileSystemProtocolGuid, reinterpret_cast<void**>(&m_FileSystem), m_ImageHandle, nullptr, UEFI::OpenProtocolGetProtocol);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("open Simple File System Protocol", status);

            m_FileSystemProtocolOpen = true;

            if (m_FileSystem == nullptr || m_FileSystem->OpenVolume == nullptr)
                return m_Output.ReportFailure("validate Simple File System Protocol", UEFI::Unsupported);

            status = m_FileSystem->OpenVolume(m_FileSystem, &m_RootDirectory);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("open boot volume", status);

            if (m_RootDirectory == nullptr)
                return m_Output.ReportFailure("validate boot volume root", UEFI::DeviceError);

            m_Output.WriteLine("[zOS/Boot] Boot volume opened.");
            return UEFI::Success;
        }

        UEFI::Status OpenKernelFile() noexcept {
            if (m_RootDirectory->Open == nullptr)
                return m_Output.ReportFailure("validate root file protocol", UEFI::Unsupported);

            static UEFI::Char16 KernelPath[] = u"\\zOS\\Kernel.elf";

            const UEFI::Status status = m_RootDirectory->Open(m_RootDirectory, &m_KernelFile, KernelPath, UEFI::FileModeRead, 0);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("open \\zOS\\Kernel.elf", status);

            if (m_KernelFile == nullptr)
                return m_Output.ReportFailure("validate kernel file handle", UEFI::DeviceError);

            m_Output.WriteLine("[zOS/Boot] Opened \\zOS\\Kernel.elf");
            return UEFI::Success;
        }

        UEFI::Status ReadKernelImage() noexcept {
            if (m_KernelFile->GetInfo == nullptr || m_KernelFile->Read == nullptr)
                return m_Output.ReportFailure("validate kernel file protocol", UEFI::Unsupported);

            UEFI::UintN information_size = 0;
            UEFI::Status status = m_KernelFile->GetInfo(m_KernelFile, &UEFI::FileInfoGuid, &information_size, nullptr);
            if (status != UEFI::BufferTooSmall) {
                const UEFI::Status failure_status = UEFI::IsError(status) ? status : UEFI::LoadError;
                return m_Output.ReportFailure("query kernel file information size", failure_status);
            }

            if (information_size < __builtin_offsetof(UEFI::FileInfo, FileName) || information_size > 65536)
                return m_Output.ReportFailure("validate kernel file information size", UEFI::VolumeCorrupted);

            status = m_BootServices->AllocatePool(UEFI::MemoryType::LoaderData, information_size, &m_FileInformationBuffer);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("allocate kernel file information", status);

            const UEFI::UintN information_capacity = information_size;
            if (m_FileInformationBuffer == nullptr) return UEFI::DeviceError;
            status = m_KernelFile->GetInfo(m_KernelFile, &UEFI::FileInfoGuid, &information_size, m_FileInformationBuffer);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("read kernel file information", status);

            if (information_size < __builtin_offsetof(UEFI::FileInfo, FileName) || information_size > information_capacity)
                return UEFI::VolumeCorrupted;
            const auto* information = static_cast<const UEFI::FileInfo*>(m_FileInformationBuffer);
            if (information->FileSize == 0 || information->FileSize > KernelImageMaximumBytes)
                return m_Output.ReportFailure("validate bounded kernel image", UEFI::LoadError);

            m_KernelImageSize = information->FileSize;

            status = m_BootServices->FreePool(m_FileInformationBuffer);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("release kernel file information", status);

            m_FileInformationBuffer = nullptr;

            status = m_BootServices->AllocatePool(UEFI::MemoryType::LoaderData, m_KernelImageSize, &m_KernelImage);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("allocate kernel image buffer", status);

            if (m_KernelImage == nullptr) return UEFI::DeviceError;
            UEFI::UintN bytes_read = m_KernelImageSize;
            status = m_KernelFile->Read(m_KernelFile, &bytes_read, m_KernelImage);
            if (UEFI::IsError(status))
                return m_Output.ReportFailure("read kernel image", status);

            if (bytes_read != m_KernelImageSize)
                return m_Output.ReportFailure("read complete kernel image", UEFI::DeviceError);

            UEFI::Uint8 extra{};
            UEFI::UintN extra_size = 1;
            status = m_KernelFile->Read(m_KernelFile, &extra_size, &extra);
            if (UEFI::IsError(status) || extra_size != 0)
                return m_Output.ReportFailure("verify kernel file end", UEFI::IsError(status) ? status : UEFI::DeviceError);

            m_Output.WriteLine("[zOS/Boot] Kernel image read into memory.");
            return UEFI::Success;
        }

        UEFI::BootServices* m_BootServices;
        UEFI::Handle m_ImageHandle;
        TextWriter& m_Output;
        UEFI::LoadedImageProtocol* m_LoadedImage{};
        UEFI::SimpleFileSystemProtocol* m_FileSystem{};
        UEFI::FileProtocol* m_RootDirectory{};
        UEFI::FileProtocol* m_KernelFile{};
        UEFI::FileProtocol* m_PackageFile{};
        UEFI::Handle m_BootDeviceHandle{};
        void* m_FileInformationBuffer{};
        void* m_KernelImage{};
        UEFI::UintN m_KernelImageSize{};
        PhysicalRange m_BootModuleStorage{};
        Uint64 m_BootModulePackageSize{};
        bool m_ReadStarted{};
        bool m_LoadedImageProtocolOpen{};
        bool m_FileSystemProtocolOpen{};
    };
}
