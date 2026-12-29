#include <Boot/UEFI/KernelLoadPlan.hpp>
#include <Boot/UEFI/Platform.hpp>
#include <Boot/UEFI/PreparedHandoff.hpp>

#include <cassert>
#include <cstdlib>
#include <cstring>

namespace {
    namespace F = Zos::Boot::UEFI;
    namespace E = Zos::ExecutableFormat;
    using namespace Zos::Boot;

    struct TestImage {
        E::Header Header{};
        E::ProgramHeader Programs[2]{};
        Uint8 Padding[8192 - sizeof(E::Header) - 2 * sizeof(E::ProgramHeader)]{};
    };
    static_assert(sizeof(TestImage) == 8192);

    TestImage MakeImage() {
        TestImage image{};
        auto& h = image.Header;
        h.Identification[0] = E::Magic0;
        h.Identification[1] = E::Magic1;
        h.Identification[2] = E::Magic2;
        h.Identification[3] = E::Magic3;
        h.Identification[4] = E::Class64;
        h.Identification[5] = E::LittleEndian;
        h.Identification[6] = E::CurrentVersion;
        h.Type = E::FileType::Executable;
        h.MachineValue = E::Machine::AMD64;
        h.Version = E::CurrentVersion;
        h.Entry = 0x100000;
        h.HeaderSize = sizeof(E::Header);
        h.ProgramHeaderOffset = sizeof(E::Header);
        h.ProgramHeaderEntrySize = sizeof(E::ProgramHeader);
        h.ProgramHeaderCount = 2;
        image.Programs[0] = {E::ProgramType::Load, E::Read | E::Execute,
            4096, 0x100000, 0x100000, 16, 4096, 4096};
        image.Programs[1] = {E::ProgramType::Load, E::Read | E::Write,
            0, 0x101000, 0x101000, 0, 4096, 4096};
        return image;
    }

    void TestImages() {
        auto image = MakeImage();
        E::ImageView view;
        assert(view.Initialize(&image, sizeof(image), E::FileType::Executable, 2) == E::ImageError::Success);
        assert(view.Programs[1].VirtualAddress == 0x101000);
        assert(view.Initialize(&image, sizeof(image), E::FileType::Dynamic, 2) == E::ImageError::Type);
        assert(view.FileHeader == nullptr && view.Programs == nullptr);
        assert(view.Initialize(&image, sizeof(E::Header), E::FileType::Executable, 2) == E::ImageError::ProgramTable);
        assert(view.Initialize(&image, sizeof(image), E::FileType::Executable, 1) == E::ImageError::ProgramLimit);
        assert(view.Initialize(nullptr, sizeof(image), E::FileType::Executable, 2) == E::ImageError::TooSmall);
        image.Header.ProgramHeaderOffset = 8;
        assert(view.Initialize(&image, sizeof(image), E::FileType::Executable, 2) == E::ImageError::ProgramTable);
        image.Header.ProgramHeaderOffset = ~Uint64{0};
        assert(view.Initialize(&image, sizeof(image), E::FileType::Executable, 2) == E::ImageError::ProgramTable);
        KernelLoadPlan plan{};
        image = MakeImage();
        assert(plan.Build(&image, sizeof(image)) == nullptr);
        assert(plan.Entry == 0x100000 && plan.Allocation.Base == 0x100000 &&
            plan.Allocation.Size == 8192 && plan.LoadCount == 2);
        const auto rejected = [&]() {
            assert(plan.Build(&image, sizeof(image)) != nullptr);
            assert(plan.Image.FileHeader == nullptr && plan.Allocation.Size == 0);
            image = MakeImage();
        };
        image.Header.Entry += 16; rejected(); // executable zero-fill is not an entry
        image.Header.Entry = 0x101000; rejected();
        image.Programs[0].Flags |= E::Write; rejected();
        image.Programs[0].Alignment = 3; rejected();
        image.Programs[0].FileSize = 4097; rejected();
        image.Programs[0].Offset = ~Uint64{0}; rejected();
        image.Programs[0].MemorySize = ~Uint64{0}; rejected();
        image.Programs[0].PhysicalAddress += 4096; rejected();
        image.Programs[1].PhysicalAddress = image.Programs[1].VirtualAddress = 0x100000; rejected();
        image.Programs[1].PhysicalAddress = image.Programs[1].VirtualAddress = 0x10000000; rejected();
        image.Programs[1].Type = E::ProgramType::Interpreter; rejected();
        assert(plan.Build(&image, KernelImageMaximumBytes + 1) != nullptr);
    }

    void TestPlatform() {
        AcpiRsdp rsdp{};
        std::memcpy(rsdp.Signature, "RSD PTR ", 8);
        rsdp.RsdtAddress = 0x1000;
        const auto checksum = [](const void* data, unsigned count) {
            unsigned sum = 0;
            const auto* bytes = static_cast<const Uint8*>(data);
            for (unsigned i = 0; i < count; ++i) sum += bytes[i];
            return static_cast<Uint8>(0u - sum);
        };
        rsdp.Checksum = checksum(&rsdp, 20);
        F::ConfigurationTable table{F::Acpi10TableGuid, &rsdp};
        F::SystemTable system{};
        system.ConfigurationTableCount = 1;
        system.ConfigurationTables = &table;
        TextWriter output(system, nullptr);
        F::UintN address{};
        assert(ResolvePlatformTables(&system, output, address) == F::Success);
        assert(address == reinterpret_cast<F::UintN>(&rsdp));
        ++rsdp.Checksum;
        assert(ResolvePlatformTables(&system, output, address) == F::LoadError && address == 0);
        --rsdp.Checksum;
        table.VendorGuid = F::Acpi20TableGuid;
        assert(ResolvePlatformTables(&system, output, address) == F::LoadError);
        rsdp.Revision = 2;
        rsdp.Length = sizeof(rsdp);
        rsdp.XsdtAddress = 0x2000;
        rsdp.Checksum = 0;
        rsdp.Checksum = checksum(&rsdp, 20);
        rsdp.ExtendedChecksum = checksum(&rsdp, sizeof(rsdp));
        assert(ResolvePlatformTables(&system, output, address) == F::Success);
    }

    alignas(4096) Uint8 storage[5][65536]{};
    bool live[5]{};
    F::UintN counts[5]{};
    unsigned allocations{}, frees{}, fail_at{}, exit_calls{}, map_calls{};
    enum class MapMode { Normal, Malformed, GrowForever, GrowOnce };
    MapMode map_mode{};
    bool final_query{};
    F::Status Allocate(F::AllocateType, F::MemoryType, F::UintN pages, F::PhysicalAddress* base) {
        assert(exit_calls == 0 && pages <= 16);
        ++allocations;
        if (allocations == fail_at) return F::OutOfResources;
        for (unsigned i = 0; i < 5; ++i) if (!live[i]) {
            live[i] = true;
            counts[i] = pages;
            *base = reinterpret_cast<F::PhysicalAddress>(storage[i]);
            return F::Success;
        }
        std::abort();
    }
    F::Status Free(F::PhysicalAddress base, F::UintN pages) {
        assert(exit_calls == 0);
        for (unsigned i = 0; i < 5; ++i) if (base == reinterpret_cast<F::PhysicalAddress>(storage[i])) {
            assert(live[i] && counts[i] == pages);
            live[i] = false;
            ++frees;
            return F::Success;
        }
        std::abort();
    }
    F::Status Map(F::UintN* size, F::MemoryDescriptor* map, F::UintN* key, F::UintN* stride, F::Uint32* version) {
        *stride = sizeof(F::MemoryDescriptor);
        *version = 1;
        if (map == nullptr) { *size = *stride; return F::BufferTooSmall; }
        final_query = true;
        ++map_calls;
        if (map_mode == MapMode::Malformed) { *size = 0; return F::Success; }
        if (map_mode == MapMode::GrowForever || (map_mode == MapMode::GrowOnce && map_calls == 1)) {
            *size = *size + 128; return F::BufferTooSmall;
        }
        *size = *stride;
        *key = map_calls;
        return F::Success;
    }
    F::Status Exit(F::Handle, F::UintN key) {
        assert(final_query && key == map_calls);
        ++exit_calls;
        return exit_calls == 1 ? F::InvalidParameter : F::Success;
    }
    void Set(void* data, F::UintN size, F::Uint8 value) { std::memset(data, value, size); }
    void Reset(MapMode mode, unsigned failure) {
        for (bool value : live) assert(!value);
        allocations = frees = exit_calls = map_calls = 0;
        final_query = false;
        map_mode = mode;
        fail_at = failure;
    }
    void Handoff(MapMode mode, unsigned failure, bool complete) {
        Reset(mode, failure);
        F::SystemTable system{};
        F::BootServices services{};
        services.AllocatePages = Allocate;
        services.FreePages = Free;
        services.GetMemoryMap = Map;
        services.SetMem = Set;
        services.ExitBootServices = Exit;
        TextWriter output(system, nullptr);
        {
            PreparedHandoff handoff(services, nullptr, output, 0x100000, {0x100000, 4096}, 0x2000, {0x3000, 4096}, 64);
            const auto status = handoff.PrepareHandoff();
            if (failure != 0) assert(status == F::OutOfResources);
            else {
                assert(status == F::Success);
                assert(handoff.PrepareHandoff() == F::InvalidParameter);
                if (complete) assert(F::IsError(handoff.CompleteHandoff()));
            }
        }
        assert(exit_calls == 0);
        for (bool value : live) assert(!value);
        assert(frees == allocations - (failure != 0 ? 1 : 0));
    }
}

// A successful simulated transfer terminates the test process without invoking
// firmware-owned destructors, just as the real transfer never returns.
extern "C" [[noreturn]] void Zos::Boot::TransferControl(F::PhysicalAddress entry,
    F::PhysicalAddress stack, const BootEnvironment* env) noexcept {
    assert(exit_calls == 2 && map_calls == 3 && allocations == 4 && frees == 1);
    assert(entry == 0x100000 && env->KernelEntryPoint == entry && env->Signature == EnvironmentSignature);
    assert(stack == env->KernelStack.Base + env->KernelStack.Size);
    assert(env->MemoryMapSize == sizeof(F::MemoryDescriptor) && env->MemoryDescriptorVersion == 1);
    assert(env->MemoryMapStorage.Size >= env->MemoryMapSize);
    std::exit(0);
}

int main(int argc, char**) {
    if (argc > 1) {
        Handoff(MapMode::GrowOnce, 0, true);
        return 1; // must transfer, not return
    }
    TestImages();
    TestPlatform();
    for (unsigned failure = 1; failure <= 3; ++failure) Handoff(MapMode::Normal, failure, false);
    Handoff(MapMode::Malformed, 0, true);
    Handoff(MapMode::GrowForever, 0, true);
}
