"""Build dependency-ordered verification plans without executing anything."""
from __future__ import annotations

from pathlib import Path
import sys

from .Model import Boot, Task


MODES = ("Smoke", "Acceptance", "Stress", "Soak", "All")
CONFIGURATIONS = ("Debug", "Release")
PROFILES = ("Full", "Core")


def make_plan(root: Path, args) -> tuple[Task, ...]:
    tasks: list[Task] = []
    configurations = tuple(dict.fromkeys(args.configuration))
    profiles = tuple(dict.fromkeys(args.tests))
    py = sys.executable

    def host(key: str, name: str, *arguments: str, requires: tuple[str, ...] = ()) -> None:
        tasks.append(Task(key, "Host", name, f"Host/{key}.log", tuple(map(str, arguments)), requires))

    if args.mode in ("Acceptance", "All") or args.host_only:
        host("Syntax", "Python, SCons and shell syntax", py, root / "Tools/Verify.py", "--syntax-only")
        host("Tooling", "Tooling contracts", py, root / "Tools/Tests/Tooling.py", requires=("Syntax",))
        compiler = ("--cxx", args.cxx) if args.cxx else ()
        for key, name, options in (
            ("Foundation", "Foundational primitives", ()),
            ("SecurityPolicy", "Security policy", ("--sanitize",)),
            ("BootPackage", "Boot package", ()),
            ("ExecutableAdmission", "ELF admission and UEFI handoff", ()),
            ("DriverSelection", "Driver and device contracts", ()),
            ("PciResources", "PCI, DMA and IOMMU", ()),
            ("SchedulerRuntime", "Scheduler and deferred runtime", ()),
            ("ObjectLifecycle", "Kernel object lifecycle", ()),
        ):
            host(key, name, py, root / f"Tools/Test{key}.py", *options, *compiler, requires=("Syntax",))
    if args.host_only:
        return tuple(tasks)

    host_keys = tuple(task.key for task in tasks)
    environment_options = ("--report-only",) if args.skip_environment_check else ()
    host("Environment", "Development environment", py, root / "Tools/VerifyDevEnv.py", *environment_options)
    builds = {}
    scenarios: list[Boot] = []
    for configuration in configurations:
        for profile in profiles:
            build = f"{configuration}-{profile}"
            if not args.skip_build:
                key = f"Build/{build}"
                builds[build] = key
                tasks.append(Task(key, "Builds", f"{configuration} / {profile}", f"Builds/{build}.log",
                                  (py, str(root / "Build.py"), "build", "verify", f"Configuration={configuration}",
                                   f"Tests={profile}", f"-j{args.jobs}"), ("Environment",)))
            modes = (False,) if profile == "Core" else (
                (True,) if args.iommu == "translated" or (args.iommu == "auto" and args.mode == "Smoke") else
                (False,) if args.iommu == "untranslated" else (True, False))
            scenarios.extend(Boot(configuration, profile, iommu, args.settle) for iommu in modes)

    def boot_task(boot: Boot, section: str, attempt: int | None = None, requires: tuple[str, ...] = ()) -> str:
        name = boot.name + (f"-{attempt:03d}" if attempt is not None else "")
        key = f"{section}/{name}"
        build = builds.get(f"{boot.configuration}-{boot.profile}")
        dependencies = ("Environment",) + ((build,) if build else ()) + requires
        tasks.append(Task(key, section, name.replace("-", " / "), f"{section}/{name}.log",
                          requires=tuple(dict.fromkeys(dependencies)), boot=boot))
        return key

    acceptance = {}
    if args.mode in ("Smoke", "Acceptance", "All"):
        for boot in scenarios:
            acceptance[boot.name] = boot_task(boot, "Boots")
    if args.mode in ("Stress", "All"):
        for boot in scenarios:
            dependencies = host_keys + ((acceptance[boot.name],) if boot.name in acceptance else ())
            for attempt in range(1, args.iterations + 1):
                boot_task(boot, "Stress", attempt, dependencies)
    if args.mode in ("Soak", "All"):
        for boot in scenarios:
            dependencies = host_keys + ((acceptance[boot.name],) if boot.name in acceptance else ())
            if args.mode == "All":
                dependencies += tuple(f"Stress/{boot.name}-{attempt:03d}" for attempt in range(1, args.iterations + 1))
            boot_task(Boot(boot.configuration, boot.profile, boot.iommu, args.duration), "Soak", requires=dependencies)

    return tuple(tasks)
