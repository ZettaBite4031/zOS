#include <Boot/UEFI/BootPackageReader.hpp>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
    using namespace Zos::Boot;
    namespace Firmware = Zos::Boot::UEFI;

    std::vector<Uint8> Read(const char* path) {
        std::ifstream file(path, std::ios::binary);
        assert(file);
        return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    }

    void Reject(const std::vector<Uint8>& bytes) {
        BootPackage package;
        assert(!package.Initialize(bytes.data(), bytes.size()));
        assert(package.Count() == 0);
        assert(package.Find("Hello.sys", BootModuleKind::Driver).Data == nullptr);
    }

    void TestPackage(const std::vector<Uint8>& bytes, const std::vector<Uint8>& empty) {
        BootPackage package;
        assert(package.Initialize(bytes.data(), bytes.size()));
        assert(package.Count() == 2);
        const auto first = package.Find("Hello.sys", BootModuleKind::Driver);
        assert(first.Data != nullptr && first.Size == 3 && first.Data[0] == 1 && first.Data[2] == 3);
        const auto second = package.Find("Other.sys", BootModuleKind::Driver);
        assert(second.Data != nullptr && second.Size == 5 && second.Data[4] == 8);
        assert(package.Find("Missing.sys", BootModuleKind::Driver).Data == nullptr);
        assert(std::strcmp(package.Name(0), "Hello.sys") == 0 && std::strcmp(package.Name(1), "Other.sys") == 0);
        assert(package.Image(0).Data == first.Data && package.Image(0).Size == first.Size);
        assert(package.Image(1).Data == second.Data && package.Image(1).Size == second.Size);
        assert(package.Name(2) == nullptr && package.Image(2).Data == nullptr);
        assert(!package.Initialize(bytes.data(), bytes.size()));
        package.Reset();
        assert(package.Initialize(empty.data(), empty.size()) && package.Count() == 0);
        assert(package.Name(0) == nullptr && package.Image(0).Data == nullptr);
        package.Reset();

        for (size_t length = 0; length < bytes.size(); length++) {
            BootPackage truncated;
            assert(!truncated.Initialize(bytes.data(), length));
        }

        const size_t offsets[]{ 0, 8, 12, 16, 24, 28, 32, 40, 72, 76, 80, 88, 96, 168, 179 };
        for (const auto offset : offsets) {
            auto corrupt = bytes;
            corrupt[offset] ^= 0x80;
            Reject(corrupt);
        }

        auto duplicate = bytes;
        std::memcpy(duplicate.data() + 104, duplicate.data() + 40, MaximumBootModuleNameBytes);
        duplicate[104] = 'h';
        Reject(duplicate);

        auto overlap = bytes;
        std::memcpy(overlap.data() + 144, overlap.data() + 80, 8);
        Reject(overlap);

        auto trailing = empty;
        trailing.push_back(0);
        trailing[16]++;
        Reject(trailing);

        // A structurally valid payload mutation must still fail the pinned digest.
        auto modified = bytes;
        modified.back() ^= 1;
        assert(package.Initialize(modified.data(), modified.size()));
        assert(!SHA256::Matches(modified.data(), modified.size(), ExpectedBootPackageDigest()));
    }

    alignas(4096) Uint8 g_Backing[4096];
    const std::vector<Uint8>* g_File{};
    size_t g_Position{};
    bool g_Allocated{};
    bool g_Opened{};
    bool g_RejectOpen{};
    bool g_ShortRead{};
    bool g_RejectClose{};
    Firmware::FileProtocol g_Handle{};

    Firmware::Status Open(Firmware::FileProtocol*, Firmware::FileProtocol** file, Firmware::Char16*, Uint64, Uint64) {
        if (g_RejectOpen) return Firmware::NotFound;
        assert(!g_Opened);
        g_Opened = true;
        g_Position = 0;
        *file = &g_Handle;
        return Firmware::Success;
    }

    Firmware::Status Close(Firmware::FileProtocol*) {
        assert(g_Opened);
        if (g_RejectClose) return Firmware::DeviceError;
        g_Opened = false;
        return Firmware::Success;
    }

    Firmware::Status Info(Firmware::FileProtocol*, const Firmware::Guid*, Firmware::UintN* size, void* output) {
        assert(g_Opened && *size >= sizeof(Firmware::FileInfo));
        auto* info = static_cast<Firmware::FileInfo*>(output);
        info->FileSize = g_File->size();
        *size = sizeof(Firmware::FileInfo);
        return Firmware::Success;
    }

    Firmware::Status ReadFile(Firmware::FileProtocol*, Firmware::UintN* size, void* output) {
        assert(g_Opened);
        auto count = std::min<size_t>(*size, g_File->size() - g_Position);
        if (g_ShortRead && count != 0) count--;
        if (count != 0) std::memcpy(output, g_File->data() + g_Position, count);
        g_Position += count;
        *size = count;
        return Firmware::Success;
    }

    Firmware::Status Allocate(Firmware::AllocateType type, Firmware::MemoryType memory, Firmware::UintN pages, Firmware::PhysicalAddress* address) {
        assert(!g_Allocated && type == Firmware::AllocateType::MaximumAddress &&
            memory == Firmware::MemoryType::LoaderData && pages == 1);
        g_Allocated = true;
        *address = reinterpret_cast<Uint64>(g_Backing);
        return Firmware::Success;
    }

    Firmware::Status Free(Firmware::PhysicalAddress address, Firmware::UintN pages) {
        assert(g_Allocated && address == reinterpret_cast<Uint64>(g_Backing) && pages == 1);
        g_Allocated = false;
        return Firmware::Success;
    }

    void SetMem(void* data, Firmware::UintN size, Uint8 value) { std::memset(data, value, size); }

    void TestFirmware(const std::vector<Uint8>& bytes) {
        Firmware::BootServices services{};
        services.AllocatePages = &Allocate;
        services.FreePages = &Free;
        services.SetMem = &SetMem;
        Firmware::FileProtocol root{};
        root.Open = &Open;
        g_Handle.Close = &Close;
        g_Handle.Read = &ReadFile;
        g_Handle.GetInfo = &Info;

        PhysicalRange storage{};
        Uint64 size{};
        Firmware::FileProtocol* file{};
        g_File = &bytes;
        assert(Firmware::ReadBootPackage(services, root, storage, size, file) == Firmware::Success);
        assert(g_Allocated && !g_Opened && size == bytes.size() && storage.Size == sizeof(g_Backing));
        assert(std::memcmp(g_Backing, bytes.data(), bytes.size()) == 0);
        assert(Free(storage.Base, 1) == Firmware::Success);
        storage = {};
        size = 0;

        auto tampered = bytes;
        tampered.back() ^= 1;
        g_File = &tampered;
        assert(Firmware::IsError(Firmware::ReadBootPackage(services, root, storage, size, file)));
        assert(!g_Allocated && !g_Opened && storage.Size == 0 && size == 0);

        g_File = &bytes;
        g_ShortRead = true;
        assert(Firmware::IsError(Firmware::ReadBootPackage(services, root, storage, size, file)));
        assert(!g_Allocated && !g_Opened && storage.Size == 0 && size == 0);
        g_ShortRead = false;

        g_RejectClose = true;
        assert(Firmware::IsError(Firmware::ReadBootPackage(services, root, storage, size, file)));
        assert(!g_Allocated && g_Opened && file == &g_Handle && storage.Size == 0 && size == 0);
        g_RejectClose = false;
        assert(file->Close(file) == Firmware::Success);
        file = nullptr;

        g_RejectOpen = true;
        assert(Firmware::IsError(Firmware::ReadBootPackage(services, root, storage, size, file)));
        assert(!g_Allocated && !g_Opened && storage.Size == 0 && size == 0);
        g_RejectOpen = false;
    }
}

int main(int argc, char** argv) {
    assert(argc >= 3 && (argc - 3) % 2 == 0);
    const auto bytes = Read(argv[1]);
    const auto empty = Read(argv[2]);
    assert(SHA256::Matches(bytes.data(), bytes.size(), ExpectedBootPackageDigest()));
    TestPackage(bytes, empty);
    TestFirmware(bytes);

    for (int i = 3; i < argc; i += 2) {
        const auto data = Read(argv[i]);
        Uint8 expected[SHA256::DigestSize];
        for (Uint64 j = 0; j < SHA256::DigestSize; j++) {
            unsigned int byte{};
            assert(std::sscanf(argv[i + 1] + j * 2, "%2x", &byte) == 1);
            expected[j] = static_cast<Uint8>(byte);
        }
        assert(SHA256::Matches(data.data(), data.size(), expected));
    }
    std::puts("PASS: boot package parsing, SHA-256 vectors, and firmware admission/cleanup");
}
