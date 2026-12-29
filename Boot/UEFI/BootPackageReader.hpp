#pragma once

#include <Boot/BootPackage.hpp>
#include <Boot/Sha256.hpp>
#include <Boot/UEFI/UEFI.hpp>

namespace Zos::Boot {
    // Generated from the exact package selected by the build.
    [[nodiscard]] const Uint8* ExpectedBootPackageDigest() noexcept;

    namespace UEFI {
        [[nodiscard]] inline Status ReadBootPackage(BootServices& services, FileProtocol& root, PhysicalRange& storage, Uint64& size, FileProtocol*& file) noexcept {
            if (file != nullptr || root.Open == nullptr || storage.Base != 0 || storage.Size != 0 || size != 0 ||
                services.AllocatePages == nullptr || services.FreePages == nullptr || services.SetMem == nullptr)
                return InvalidParameter;

            static Char16 path[] = u"\\zOS\\BootModules.zbp";
            Status status = root.Open(&root, &file, path, FileModeRead, 0);
            if (IsError(status)) return status;
            if (file == nullptr || file->Close == nullptr) return DeviceError;

            const auto read = [&]() noexcept -> Status {
                if (file->GetInfo == nullptr || file->Read == nullptr) return Unsupported;

                // This fixed pathname needs only a small bounded EFI_FILE_INFO buffer.
                alignas(FileInfo) Uint8 info[512];
                UintN info_size = sizeof(info);
                Status result = file->GetInfo(file, &FileInfoGuid, &info_size, info);
                if (IsError(result)) return result;
                if (info_size < __builtin_offsetof(FileInfo, FileName) || info_size > sizeof(info)) return VolumeCorrupted;

                const auto* information = reinterpret_cast<const FileInfo*>(info);
                const Uint64 file_size = information->FileSize;
                if (file_size < BootPackageHeaderSize || file_size > MaximumBootPackageBytes) return LoadError;

                constexpr Uint64 page_size = 4096;
                const UintN pages = (file_size + page_size - 1) / page_size;
                // Keep the allocation well within the kernel's direct-map aperture;
                PhysicalAddress base = 0xFFFFFFFFULL;
                result = services.AllocatePages(AllocateType::MaximumAddress, MemoryType::LoaderData, pages, &base);
                if (IsError(result)) return result;
                storage = { base, pages * page_size };
                auto* data = reinterpret_cast<Uint8*>(base);
                services.SetMem(data, storage.Size, 0);

                UintN bytes_read = file_size;
                result = file->Read(file, &bytes_read, data);
                if (IsError(result)) return result;
                if (bytes_read != file_size) return DeviceError;

                // Reject a file which grew after the information query.
                Uint8 extra;
                UintN extra_size = 1;
                result = file->Read(file, &extra_size, &extra);
                if (IsError(result)) return result;
                if (extra_size != 0) return DeviceError;

                if (!SHA256::Matches(data, file_size, ExpectedBootPackageDigest())) return LoadError;
                BootPackage package;
                if (!package.Initialize(data, file_size)) return VolumeCorrupted;

                size = file_size;
                return Success;
            };

            status = read();
            const Status close_status = file->Close(file);
            if (!IsError(close_status)) file = nullptr;
            if (!IsError(status) && IsError(close_status)) status = close_status;
            if (IsError(status) && storage.Size != 0) {
                const Status release = services.FreePages(storage.Base, storage.Size / 4096);
                if (!IsError(release)) storage = {};
                size = 0;
            }

            return status;
        }
    }
}
