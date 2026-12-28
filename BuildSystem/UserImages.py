"""One image registry owns build, embedding, and verification order."""
from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from SCons.Script import File

SOURCE_SUFFIXES = frozenset({".c", ".cc", ".cpp", ".cxx"})


@dataclass(frozen=True)
class NativeImage:
    Name: str
    Directory: str
    Symbol: str
    Definitions: tuple = ()
    Required: bool = False
    Libraries: tuple = ()
    Layout: str = "Static"


@dataclass(frozen=True)
class NativeModule:
    Name: str
    Directory: str
    Symbol: str
    Soname: str
    Version: tuple
    Embedded: bool = True


NATIVE_IMAGES = (
    NativeImage("FirstProgram", "Tests/FirstProgram", "FirstUserProgram"),
    NativeImage("CityExit", "Tests/CityPrograms", "CityExit", (("ZOS_CITY_ROLE", 1),), Layout="FixedState"),
    NativeImage("CityFault", "Tests/CityPrograms", "CityFault", (("ZOS_CITY_ROLE", 2),), Layout="FixedState"),
    NativeImage("CitySurvivor", "Tests/CityPrograms", "CitySurvivor", (("ZOS_CITY_ROLE", 3),), Layout="FixedState"),
    NativeImage("ObjectTest", "Tests/ObjectTest", "ObjectTest"),
    NativeImage("WaitTest", "Tests/WaitTest", "WaitTest", Layout="FixedState"),
    NativeImage("SectionTest", "Tests/SectionTest", "SectionTest", Layout="FixedState"),
    NativeImage("IPCTest", "Tests/IPCTest", "IPCTest", Layout="FixedState"),
    NativeImage("SystemService", "Services/SystemService", "SystemService", Required=True, Layout="SystemService"),
    NativeImage("ServiceClient", "Tests/ServiceClient", "ServiceClient", Layout="FixedState"),
    NativeImage("SecurityProbe", "Tests/SecurityProbe", "SecurityProbe", Layout="FixedState"),
    NativeImage("ModuleTest", "Tests/ModuleTest", "ModuleTest", Libraries=("ZosMath",), Layout="Dynamic"),
    NativeImage("ModuleRollbackTest", "Tests/ModuleRollbackTest", "ModuleRollbackTest", Libraries=("ZosMath", "ZosMissing"), Layout="Dynamic"),
)

NATIVE_MODULES = (
    NativeModule("ZosMath", "Tests/Modules/ZosMath", "ZosMath", "zos.math@1.zdl", (1, 0, 0)),
    NativeModule("ZosMissing", "Tests/Modules/ZosMissing", "ZosMissing", "zos.missing@1.zdl", (1, 0, 0), Embedded=False),
)


def ImageDescriptions(tests="Full"):
    if tests not in {"Full", "Core"}:
        raise ValueError("Tests must be Full or Core.")
    if len({image.Name for image in NATIVE_IMAGES}) != len(NATIVE_IMAGES) or len({image.Symbol for image in NATIVE_IMAGES}) != len(NATIVE_IMAGES):
        raise ValueError("Native image names and symbols must be unique.")
    module_names = {module.Name for module in NATIVE_MODULES}
    if any(library not in module_names for image in NATIVE_IMAGES for library in image.Libraries):
        raise ValueError("Native image references an unknown module.")
    for image in NATIVE_IMAGES:
        if image.Layout not in {"Static", "FixedState", "Dynamic", "SystemService"} or bool(image.Libraries) != (image.Layout == "Dynamic"):
            raise ValueError(f"Native image {image.Name} has an incompatible linker layout.")
    return tuple(image for image in NATIVE_IMAGES if tests == "Full" or image.Required)


def ModuleDescriptions(tests="Full"):
    if tests not in {"Full", "Core"}:
        raise ValueError("Tests must be Full or Core.")
    if (len({module.Name for module in NATIVE_MODULES}) != len(NATIVE_MODULES) or
        len({module.Symbol for module in NATIVE_MODULES}) != len(NATIVE_MODULES) or
        len({module.Soname for module in NATIVE_MODULES}) != len(NATIVE_MODULES)):
        raise ValueError("Native module names, symbols, and SONAMEs must be unique.")
    return NATIVE_MODULES if tests == "Full" else ()


def _sources(directory):
    return sorted(path for path in directory.rglob("*") if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES)


def BuildRuntimeObjects(environment, output_root, repo_root):
    directory = Path(repo_root) / "User" / "Runtime"
    sources = _sources(directory)
    if not sources:
        raise RuntimeError("Native user runtime contains no translation units.")
    return [environment.Object(target=f"{output_root}/User/Runtime/{source.relative_to(directory).as_posix()}{environment['OBJSUFFIX']}",
                               source=File(str(source))) for source in sources]


def BuildNativeElf(environment, output_root, output_name, source_paths, runtime_objects, linker_script, source_root=None, libraries=()):
    sources = [Path(str(path)).resolve() for path in source_paths]
    if not sources:
        raise ValueError(f"Native image {output_name} has no sources.")
    directory = Path(source_root).resolve() if source_root is not None else sources[0].parent
    targets = [f"{output_root}/User/{output_name}/Objects/{source.relative_to(directory).as_posix()}{environment['OBJSUFFIX']}" for source in sources]
    if len(set(targets)) != len(targets):
        raise ValueError(f"Native image {output_name} contains duplicate source paths.")
    objects = [environment.Object(target=target, source=File(str(source))) for target, source in zip(targets, sources, strict=True)]
    link_flags = "$DYNAMIC_USER_LINKFLAGS" if libraries else "$USER_LINKFLAGS"
    program = environment.Command(target=f"{output_root}/User/{output_name}/{output_name}.elf", source=[*objects, *runtime_objects, *libraries],
                                  action=f"$LINK {link_flags} --script=$USER_LINKER_SCRIPT --entry=_start -o $TARGET $SOURCES",
                                  USER_LINKER_SCRIPT=linker_script.abspath)
    environment.Depends(program, linker_script)
    return program


def BuildNativeModules(environment, output_root, repo_root, tests="Full"):
    modules = []
    linker_script = File(str(Path(repo_root) / "User" / "Modules" / "Linker.ld"))
    for module in ModuleDescriptions(tests):
        directory = Path(repo_root) / "User" / module.Directory
        selected = environment.Clone()
        selected.Append(CCFLAGS=["-fPIC", "-fvisibility=hidden"])
        sources = _sources(directory)
        if not sources:
            raise RuntimeError(f"Native module {module.Name} has no sources")
        objects = [selected.Object(
            target=f"{output_root}/User/Modules/{module.Name}/Objects/{source.relative_to(directory).as_posix()}{selected['OBJSUFFIX']}",
            source=File(str(source))) for source in sources]
        image = selected.Command(target=f"{output_root}/User/Modules/{module.Name}/{module.Soname}", source=objects,
            action="$LINK $ZDL_LINKFLAGS --soname=$ZDL_SONAME --script=$ZDL_LINKER_SCRIPT -o $TARGET $SOURCES",
            ZDL_SONAME=module.Soname, ZDL_LINKER_SCRIPT=linker_script.abspath)
        selected.Depends(image, linker_script)
        modules.append((module, image[0]))
    return modules


def BuildNativeImages(environment, output_root, repo_root, runtime_objects, modules, tests="Full"):
    module_nodes = {module.Name: node for module, node in modules}
    images = []
    for image in ImageDescriptions(tests):
        directory = Path(repo_root) / "User" / image.Directory
        selected = environment.Clone()
        selected.Append(CPPDEFINES=list(image.Definitions))
        program = BuildNativeElf(selected, output_root, image.Name, _sources(directory), runtime_objects,
                                 File(str(Path(repo_root) / "User" / "Linker" / f"{image.Layout}.ld")), directory,
                                 tuple(module_nodes[name] for name in image.Libraries))
        images.append((image, program[0]))
    return images
