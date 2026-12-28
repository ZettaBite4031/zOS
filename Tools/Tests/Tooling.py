"""Host regressions for boot verdicts, build contracts, and environment checks."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import types
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "BuildSystem"))
from Toolchain import Toolchain, LLVM_VERSION, SCONS_VERSION


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


Smoke = load("zos_smoke_test", ROOT / "Tools/SmokeTest.py")


class BuildEnvironment(dict):
    def __init__(self, **kwargs):
        super().__init__(kwargs)
        self.objects = []
        self.commands = []

    def Append(self, **kwargs):
        for key, value in kwargs.items():
            self.setdefault(key, []).extend(value)

    def Object(self, **kwargs):
        self.objects.append(kwargs)
        return kwargs["target"]

    def Command(self, **kwargs):
        self.commands.append(kwargs)
        return [kwargs["target"]]

    def Depends(self, *args):
        pass


script = types.ModuleType("SCons.Script")
script.File = lambda path: path
script.Environment = BuildEnvironment
with patch.dict(sys.modules, {"SCons": types.ModuleType("SCons"), "SCons.Script": script}):
    Images = load("zos_image_rules", ROOT / "BuildSystem/UserImages.py")
    Environments = load("zos_environments", ROOT / "BuildSystem/Environments.py")


class SmokeVerdictTests(unittest.TestCase):
    def test_deadline_with_all_milestones_passes(self):
        self.assertEqual(Smoke.EvaluateBoot("\n".join(Smoke.REQUIRED), None), ())

    def test_every_unexpected_exit_fails_after_milestones(self):
        for code in (0, 23, -9):
            with self.subTest(code=code):
                errors = Smoke.EvaluateBoot("\n".join(Smoke.REQUIRED), code)
                self.assertTrue(any("exited unexpectedly" in error for error in errors))

    def test_fatal_and_missing_milestones_fail_at_deadline(self):
        self.assertTrue(Smoke.EvaluateBoot("\n".join(Smoke.REQUIRED) + "\nFATAL: test", None))
        self.assertTrue(Smoke.EvaluateBoot("", None))

    def test_profiles_do_not_accept_each_others_transcripts(self):
        core = "\n".join(Smoke.CORE_REQUIRED)
        self.assertEqual(Smoke.EvaluateBoot(core, None, "Core"), ())
        self.assertTrue(Smoke.EvaluateBoot(core, None, "Full"))

    def test_dma_modes_require_distinct_milestones(self):
        translated = "\n".join(Smoke.REQUIRED)
        untranslated = "\n".join(marker for marker in Smoke.REQUIRED
                                 if not marker.startswith(("[zOS/Step31C]", "[zOS/IOMMU] VT-d translation active")))
        untranslated += "\n[zOS/IOMMU] DMAR absent; untranslated fixture DMA only."
        self.assertEqual(Smoke.EvaluateBoot(translated, None, "Full", True), ())
        self.assertEqual(Smoke.EvaluateBoot(untranslated, None, "Full", False), ())
        self.assertTrue(Smoke.EvaluateBoot(translated, None, "Full", False))
        self.assertTrue(Smoke.EvaluateBoot(untranslated, None, "Full", True))

    def test_timeout_must_be_finite_and_positive(self):
        for value in ("nan", "inf", "0", "-1"):
            with self.subTest(value=value), patch.object(sys, "argv", ["SmokeTest.py", f"--timeout={value}"]), patch("sys.stderr"):
                with self.assertRaises(SystemExit) as error:
                    Smoke.main()
                self.assertEqual(error.exception.code, 2)

    def test_real_child_exit_status_reaches_the_verdict(self):
        output, code = Smoke.RunBoot([sys.executable, "-c", "print('ready'); raise SystemExit(23)"], ROOT, 5)
        self.assertEqual(code, 23)
        self.assertIn("ready", output)
        self.assertTrue(Smoke.EvaluateBoot("\n".join(Smoke.REQUIRED) + output, code))

    def test_deadline_stops_and_collects_a_live_child(self):
        output, code = Smoke.RunBoot([sys.executable, "-c", "import signal; print('ready', flush=True); signal.pause()"], ROOT, 0.3)
        self.assertIsNone(code)
        self.assertIn("ready", output)


class ImageBuildTests(unittest.TestCase):
    def test_sources_keep_directory_and_language_identity(self):
        environment = BuildEnvironment(OBJSUFFIX=".o")
        base = Path("/tmp/zos-build-contract")
        sources = [base / "a/Main.cpp", base / "b/Main.cpp", base / "a/Main.c"]
        Images.BuildNativeElf(environment, "out", "Probe", sources, [], types.SimpleNamespace(abspath="Linker.ld"), base)
        targets = [entry["target"] for entry in environment.objects]
        self.assertEqual(len(set(targets)), 3)
        self.assertTrue(any("a/Main.cpp.o" in target for target in targets))
        self.assertTrue(any("b/Main.cpp.o" in target for target in targets))
        self.assertTrue(any("a/Main.c.o" in target for target in targets))

    def test_native_elf_selects_defined_link_flags(self):
        source = Path("/tmp/zos/Main.cpp")
        script = types.SimpleNamespace(abspath="Linker.ld")
        for libraries, flags in (((), "$USER_LINKFLAGS"), (("Math.zdl",), "$DYNAMIC_USER_LINKFLAGS")):
            with self.subTest(libraries=libraries):
                environment = BuildEnvironment(OBJSUFFIX=".o")
                Images.BuildNativeElf(environment, "out", "Probe", [source], [], script, libraries=libraries)
                self.assertEqual(environment.commands[0]["action"].split()[1], flags)

    def test_duplicate_source_is_rejected(self):
        source = Path("/tmp/zos/Main.cpp")
        with self.assertRaises(ValueError):
            Images.BuildNativeElf(BuildEnvironment(OBJSUFFIX=".o"), "out", "Probe", [source, source], [], types.SimpleNamespace(abspath="Linker.ld"))

    def test_source_cannot_escape_its_root(self):
        with self.assertRaises(ValueError):
            Images.BuildNativeElf(BuildEnvironment(OBJSUFFIX=".o"), "out", "Probe", ["/tmp/outside.cpp"], [], types.SimpleNamespace(abspath="Linker.ld"), "/tmp/inside")

    def test_registry_and_core_selection_remain_unambiguous(self):
        full = Images.ImageDescriptions("Full")
        core = Images.ImageDescriptions("Core")
        self.assertTrue(core and all(image.Required for image in core))
        self.assertLess(len(core), len(full))
        with patch.object(Images, "NATIVE_IMAGES", (full[0], full[0])):
            with self.assertRaises(ValueError):
                Images.ImageDescriptions()
        with self.assertRaises(ValueError):
            Images.ImageDescriptions("unknown")
        modules = Images.ModuleDescriptions("Full")
        self.assertTrue(modules)
        self.assertEqual(Images.ModuleDescriptions("Core"), ())
        with patch.object(Images, "NATIVE_MODULES", (modules[0], modules[0])):
            with self.assertRaises(ValueError):
                Images.ModuleDescriptions()

    def test_c_and_cpp_share_target_and_safety_flags(self):
        toolchain = types.SimpleNamespace(Bin=Path("/tmp/bin"), Clang="clang", ClangXX="clang++", Lld="ld.lld", LldLink="lld-link")
        for create, target in ((Environments.CreateKernelEnvironment, "x86_64-unknown-none-elf"),
                               (Environments.CreateUserEnvironment, "x86_64-unknown-none-elf"),
                               (Environments.CreateUefiEnvironment, "x86_64-pc-win32-coff")):
            with self.subTest(target=target, factory=create.__name__):
                environment = create(ROOT, toolchain, "Release")
                common = environment["CCFLAGS"]
                self.assertIn(f"--target={target}", common)
                self.assertIn("-ffreestanding", common)
                self.assertIn("-O2", common)
                self.assertIn("-std=c17", environment["CFLAGS"])
                self.assertIn("-std=c++23", environment["CXXFLAGS"])
                if create is Environments.CreateKernelEnvironment:
                    for flag in ("-mno-red-zone", "-mno-mmx", "-mno-sse", "-mno-sse2"):
                        self.assertIn(flag, common)


class VersionTests(unittest.TestCase):
    def report(self):
        return {**{name: f"LLVM {LLVM_VERSION}" for name in ("Clang", "Clang++", "LLD", "lld-link")}, "SCons": SCONS_VERSION, "Python": "Python 3.10.12"}

    def test_pinned_versions_pass(self):
        Toolchain.ValidateVersions(self.report())

    def test_each_mismatched_pin_fails(self):
        for name in ("Clang", "Clang++", "LLD", "lld-link", "SCons", "Python"):
            with self.subTest(name=name):
                report = self.report()
                report[name] = "Python 3.9.20" if name == "Python" else "0.0.0"
                with self.assertRaises(RuntimeError):
                    Toolchain.ValidateVersions(report)

    def test_missing_manifest_and_wrong_schema_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaises(RuntimeError):
                Toolchain.Load(root)
            manifest = root / ".zos/Toolchain/Manifest.json"
            manifest.parent.mkdir(parents=True)
            manifest.write_text('{"schema":99,"toolchain":{}}')
            with self.assertRaises(RuntimeError):
                Toolchain.Load(root)


if __name__ == "__main__":
    unittest.main(verbosity=2)
