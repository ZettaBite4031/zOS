"""Build-selected, privileged native driver images."""
from pathlib import Path
from SCons.Script import File


def BuildDriverImage(kernel_environment, output_root, repo_root, name, source_directory):
    environment = kernel_environment.Clone()
    environment.Replace(CCFLAGS=[flag for flag in environment["CCFLAGS"] if flag not in {"-fno-pic", "-fno-pie"}])
    environment.Append(CCFLAGS=["-fPIC", "-fvisibility=hidden", "-fno-builtin", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables"])
    directory = Path(repo_root) / "Drivers"
    script = File(str(directory / "Driver.ld"))
    driver_object = environment.Object(target=f"{output_root}/Drivers/{name}.o", source=File(str(Path(source_directory) / f"{name}.cpp")))
    driver = environment.Command(
        target=f"{output_root}/Drivers/{name}.sys", source=driver_object,
        action="$LINK -nostdlib -shared --no-undefined --gc-sections --hash-style=sysv -Bsymbolic -z now -z norelro -z max-page-size=0x1000 --script=$DRIVER_LINKER_SCRIPT -o $TARGET $SOURCES",
        DRIVER_LINKER_SCRIPT=script.abspath)
    environment.Depends(driver, script)
    return driver
