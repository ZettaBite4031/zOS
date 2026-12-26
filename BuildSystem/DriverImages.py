"""Build-selected, privileged native driver images."""
from pathlib import Path
from SCons.Script import Action, File


def EmbedDriver(target, source, env):
    image = Path(str(source[0])).read_bytes()
    lines = ["#include <Kernel/Modules/DriverManager.hpp>", "", "namespace Zos::Kernel::Modules {", "    namespace {",
             "        alignas(16) const Memory::Uint8 g_DriverImage[]{"]
    for offset in range(0, len(image), 16):
        lines.append("            " + ", ".join(f"0x{value:02X}" for value in image[offset:offset + 16]) + ",")
    lines.extend(["        };", "    }", "", "    Executables::ExecutableImageView EmbeddedDriverImage() noexcept {",
                  "        return { g_DriverImage, sizeof(g_DriverImage) };", "    }", "}"])
    destination = Path(str(target[0]))
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 0


def BuildEmbeddedDriver(kernel_environment, output_root, repo_root):
    environment = kernel_environment.Clone()
    environment.Replace(CCFLAGS=[flag for flag in environment["CCFLAGS"] if flag not in {"-fno-pic", "-fno-pie"}])
    environment.Append(CCFLAGS=["-fPIC", "-fvisibility=hidden", "-fno-builtin", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables"])
    directory = Path(repo_root) / "Drivers"
    script = File(str(directory / "Driver.ld"))
    driver_object = environment.Object(target=f"{output_root}/Drivers/Hello.o", source=File(str(directory / "Hello/Hello.cpp")))
    driver = environment.Command(
        target=f"{output_root}/Drivers/Hello.sys", source=driver_object,
        action="$LINK -nostdlib -shared --no-undefined --gc-sections --hash-style=sysv -Bsymbolic -z now -z norelro -z max-page-size=0x1000 --script=$DRIVER_LINKER_SCRIPT -o $TARGET $SOURCES",
        DRIVER_LINKER_SCRIPT=script.abspath)
    environment.Depends(driver, script)

    embedded = kernel_environment.Command(
        target=f"{output_root}/Kernel/Generated/DriverImage.cpp", source=driver,
        action=Action(EmbedDriver, "Embedding native SYS image"))
    return kernel_environment.Object(target=f"{output_root}/Kernel/Generated/DriverImage.o", source=embedded)
