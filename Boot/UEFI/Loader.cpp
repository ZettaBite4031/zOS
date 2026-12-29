#include <Boot/UEFI/Platform.hpp>
#include <Boot/UEFI/BootInput.hpp>
#include <Boot/UEFI/KernelImage.hpp>
#include <Boot/UEFI/PreparedHandoff.hpp>

extern "C" Zos::Boot::UEFI::Status EfiMain(Zos::Boot::UEFI::Handle image, Zos::Boot::UEFI::SystemTable* system) {
    using namespace Zos::Boot;
    if (system == nullptr) return UEFI::InvalidParameter;

    TextWriter output(*system);
    auto* services = system->pBootServices;
    output.WriteLine("[zOS/Boot] UEFI Application entered.");

    if (services == nullptr)
        return output.ReportFailure("locate UEFI boot services", UEFI::InvalidParameter);

    if (services->AllocatePages == nullptr ||
        services->FreePages == nullptr ||
        services->GetMemoryMap == nullptr ||
        services->AllocatePool == nullptr ||
        services->FreePool == nullptr ||
        services->ExitBootServices == nullptr ||
        services->OpenProtocol == nullptr ||
        services->CloseProtocol == nullptr ||
        services->CopyMem == nullptr ||
        services->SetMem == nullptr)
        return output.ReportFailure("validate required boot services", UEFI::Unsupported);

    UEFI::UintN acpi{};
    auto status = ResolvePlatformTables(system, output, acpi);
    if (UEFI::IsError(status)) return status;

    BootInput input(*services, image, output);
    status = input.Read();
    if (UEFI::IsError(status)) return status;

    KernelImage kernel(*services, output);
    status = kernel.Load(input.Data(), input.Size());
    if (UEFI::IsError(status)) return status;
    status = input.ReadPackage();
    if (UEFI::IsError(status)) return status;
    status = input.CloseBootInputResources();
    if (UEFI::IsError(status)) return status;

    PreparedHandoff handoff(*services, image, output, kernel.Entry(), kernel.Range(), acpi,
        input.PackageStorage(), input.PackageSize());
    status = handoff.PrepareHandoff();
    if (UEFI::IsError(status)) return status;
    return handoff.CompleteHandoff();
}
