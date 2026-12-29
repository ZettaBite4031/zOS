"""Host regressions for boot verdicts, build contracts, and environment checks."""
from __future__ import annotations

import importlib.util
import io
import json
import os
import time
from pathlib import Path
import sys
import types
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "BuildSystem"))
sys.path.insert(0, str(ROOT / "Tools"))
from Toolchain import Toolchain, LLVM_VERSION, SCONS_VERSION


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


import Verify
import SmokeTest
from Verification.Boot import BootMonitor, COMPLETION, boot_command, required_markers
from Verification.Model import Boot, Outcome, Status, Task
from Verification.Plans import make_plan
from Verification.Reports import Reports
from Verification.Runner import Lines, run_process
from Verification.Console import Console
from Terminal import columns, fit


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
    def transcript(self, profile="Full", iommu=True):
        markers = required_markers(profile, iommu)
        return "\n".join(marker + "9" if marker.endswith("Devices: ") else marker
                         for marker in markers if marker != COMPLETION) + "\n" + COMPLETION + "\n"

    def child(self, script, *, boot=Boot("Debug", "Full", True, 0.08), timeout=1.0):
        command = (sys.executable, "-u", "-c", script)
        task = Task("test", "Boots", "test", "test.log", boot=boot)
        content = bytearray()
        lines = []
        outcome = run_process(task, command, ROOT, timeout, content.extend, lines.append, lambda *_: None)
        return outcome, bytes(content), lines

    def test_profiles_require_distinct_milestones(self):
        for profile, iommu in (("Full", True), ("Full", False), ("Core", False)):
            with self.subTest(profile=profile, iommu=iommu):
                monitor = BootMonitor(Boot("Debug", profile, iommu, 0))
                for line in self.transcript(profile, iommu).splitlines():
                    monitor.line(line, 1)
                self.assertFalse(monitor.error)
                self.assertEqual(monitor.missing, ())
                self.assertEqual(monitor.completed_at, 1)
                wrong = BootMonitor(Boot("Debug", profile, iommu, 0))
                for line in self.transcript("Full", not iommu if profile == "Full" else True).splitlines():
                    wrong.line(line, 1)
                self.assertTrue(wrong.error)
        # The handle-generation bootstrap test also executes in Core.
        monitor = BootMonitor(Boot("Debug", "Core", False, 0))
        monitor.line("[zOS/Handle] Exhausted generations retire safely.", 1)
        self.assertFalse(monitor.error)

    def test_completion_with_missing_milestones_fails(self):
        outcome, _, _ = self.child(f"print({COMPLETION!r}, flush=True); import signal; signal.pause()")
        self.assertEqual(outcome.status, Status.Failed)
        self.assertTrue(outcome.missing)
        self.assertIn("missing milestones", outcome.reason)

    def test_runtime_requires_lifecycle_and_scheduler_evidence(self):
        for profile, iommu in (("Full", True), ("Full", False), ("Core", False)):
            for missing in (
                "[zOS/Object] Owner release, closing, and final destruction verified.",
                "[zOS/Object] Mutex ownership and armed timer references drained.",
                "[zOS/Sync] Timer cancellation and close drained blocked operations.",
                "[zOS/Section] Final release returned physical pages and heap metadata.",
                "[zOS/Scheduler] Dedicated idle context initialized.",
                "[zOS/Scheduler] Final runnable exit, idle dispatch, and timer wake verified.",
                "[zOS/Process] Prepared launch rollback and reclamation verified.",
                "[zOS/Runtime] Bootstrap execution resources reclaimed.",
                "[zOS/Runtime] Bootstrap retired; IRQ-submitted supervision slept and woke repeatedly.",
            ):
                with self.subTest(profile=profile, iommu=iommu, missing=missing):
                    monitor = BootMonitor(Boot("Debug", profile, iommu, 0))
                    for line in self.transcript(profile, iommu).splitlines():
                        if line != missing:
                            monitor.line(line, 1)
                    self.assertEqual(monitor.missing, (missing,))
                    self.assertTrue(monitor.error)
                    self.assertIsNone(monitor.completed_at)

    def test_completion_is_early_and_observation_is_separate(self):
        start = time.monotonic()
        outcome, content, _ = self.child(f"import signal; print({self.transcript()!r}, end='', flush=True); signal.pause()", timeout=3)
        self.assertEqual(outcome.status, Status.Passed)
        self.assertLess(time.monotonic() - start, 2)
        self.assertIn(COMPLETION.encode(), content)
        self.assertFalse(outcome.missing)
        outcome, _, _ = self.child(f"import signal; print({self.transcript()!r}, end='', flush=True); signal.pause()",
                                   boot=Boot("Debug", "Full", True, 0.35), timeout=0.25)
        self.assertEqual(outcome.status, Status.Passed)

    def test_unexpected_exit_even_after_completion(self):
        for code in (0, 23, -9):
            with self.subTest(code=code):
                exit_command = f"os._exit({code})" if code >= 0 else "os.kill(os.getpid(), 9)"
                outcome, _, _ = self.child(f"import os; print({self.transcript()!r}, end='', flush=True); {exit_command}",
                                           boot=Boot("Debug", "Full", True, 0.3))
                self.assertEqual(outcome.status, Status.Failed)
                self.assertEqual(outcome.return_code, code)

    def test_fatal_before_and_after_completion(self):
        for prefix in ("", self.transcript()):
            with self.subTest(completed=bool(prefix)):
                outcome, content, _ = self.child(f"import signal,time; print({prefix!r}, end='', flush=True); time.sleep(0.05); print('[zOS/Test] FATAL: probe', flush=True); signal.pause()",
                                                 boot=Boot("Debug", "Full", True, 0.3))
                self.assertEqual(outcome.status, Status.Failed)
                self.assertIn("FATAL:", outcome.reason)
                self.assertIn(b"FATAL:", content)

    def test_fragmented_output_and_expected_user_fault(self):
        script = (f"import os,time,signal; data={self.transcript().encode()!r}; "
                  "print('[zOS/User] Fatal user fault contained.', flush=True); "
                  "os.write(1,data[:21]); time.sleep(.03); os.write(1,data[21:]); signal.pause()")
        outcome, content, lines = self.child(script)
        self.assertEqual(outcome.status, Status.Passed)
        self.assertIn(COMPLETION, lines)
        self.assertIn(self.transcript().encode(), content)

    def test_timeout_is_a_failure_and_child_is_reaped(self):
        outcome, content, _ = self.child("import os,signal; print(os.getpid(),flush=True); signal.pause()", timeout=0.15)
        self.assertEqual(outcome.status, Status.Timeout)
        with self.assertRaises(ProcessLookupError):
            os.kill(int(content.splitlines()[0]), 0)

    def test_shutdown_collects_final_output_and_fails_on_fatal(self):
        for message, status in (("shutdown log", Status.Passed), ("[zOS/Test] FATAL: late", Status.Failed)):
            script = (f"import signal,sys; signal.signal(signal.SIGTERM, lambda *_: (print({message!r},flush=True),sys.exit(0))); "
                      f"print({self.transcript()!r}, end='',flush=True); signal.pause()")
            outcome, content, _ = self.child(script)
            self.assertEqual(outcome.status, status)
            self.assertIn(message.encode(), content)

    def test_host_tasks_preserve_child_exit_and_final_partial_line(self):
        outcome, content, lines = self.child("import sys; sys.stdout.write('partial'); sys.stdout.flush(); sys.exit(23)", boot=None)
        self.assertEqual(outcome.status, Status.Failed)
        self.assertEqual(outcome.return_code, 23)
        self.assertEqual(content, b"partial")
        self.assertEqual(lines, ["partial"])

    def test_continuous_output_cannot_starve_deadline(self):
        outcome, _, _ = self.child("import time\nwhile True:\n print(123,flush=True)\n time.sleep(.001)", timeout=0.5)
        self.assertEqual(outcome.status, Status.Timeout)

    def test_overlong_line_cannot_fabricate_completion(self):
        monitor = BootMonitor(Boot("Debug", "Full", True, 0))
        lines = Lines(lambda line: monitor.line(line, 1))
        lines.feed(b"x" * Lines.Maximum + COMPLETION.encode() + b"\n")
        self.assertIsNone(monitor.completed_at)
        self.assertFalse(monitor.error)

    def test_cancelled_child_is_reaped(self):
        command = (sys.executable, "-u", "-c", "import os,signal; print(os.getpid(),flush=True); signal.pause()")
        task = Task("test", "Host", "test", "test.log")
        output = bytearray()
        cancelled = False
        def cancel(line):
            nonlocal cancelled
            if not cancelled:
                cancelled = True
                raise KeyboardInterrupt
        outcome = run_process(task, command, ROOT, 1, output.extend, cancel, lambda *_: None)
        self.assertEqual(outcome.status, Status.Cancelled)
        with self.assertRaises(ProcessLookupError):
            os.kill(int(output.splitlines()[0]), 0)

    def test_timeout_must_be_finite_and_positive(self):
        for value in ("nan", "inf", "0", "-1"):
            with self.subTest(value=value), patch("sys.stderr"):
                with self.assertRaises(SystemExit) as error:
                    Verify.main([f"--timeout={value}"])
                self.assertEqual(error.exception.code, 2)


class VerificationPlanTests(unittest.TestCase):
    def args(self, mode="All", **options):
        return types.SimpleNamespace(mode=mode, configuration=["Debug", "Release"], tests=["Full", "Core"],
                                     iommu="auto", settle=2, duration=60, iterations=3, jobs=2,
                                     skip_build=False, host_only=False, skip_environment_check=False,
                                     cxx=None, plain=True, verbose=False, color="never", ascii=True, **options)

    def test_all_reuses_four_builds_and_covers_six_scenarios(self):
        plan = make_plan(ROOT, self.args())
        self.assertEqual(sum(task.section == "Builds" for task in plan), 4)
        self.assertEqual(sum(task.section == "Boots" for task in plan), 6)
        self.assertEqual(sum(task.section == "Stress" for task in plan), 18)
        self.assertEqual(sum(task.section == "Soak" for task in plan), 6)
        keys = set()
        for task in plan:
            self.assertNotIn(task.key, keys)
            self.assertTrue(set(task.requires) <= keys)
            keys.add(task.key)
        self.assertEqual(len({task.log for task in plan}), len(plan))
        self.assertTrue(all(not task.boot.iommu for task in plan if task.boot and task.boot.profile == "Core"))

    def test_smoke_and_soak_are_distinct(self):
        smoke = [task for task in make_plan(ROOT, self.args("Smoke")) if task.boot]
        soak = [task for task in make_plan(ROOT, self.args("Soak")) if task.boot]
        self.assertEqual(len(smoke), 4)
        self.assertTrue(all(task.boot.observation == 2 for task in smoke))
        self.assertEqual(len(soak), 6)
        self.assertTrue(all(task.boot.observation == 60 for task in soak))

    def test_reports_unique_live_logs_and_structured_results(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            task = Task("Host/Test", "Host", "test", "Host/Test.log", ("tool",))
            reports = Reports(ROOT, root, self.args(), (task,))
            other = Reports(ROOT, root, self.args(), (task,))
            self.assertNotEqual(reports.path, other.path)
            reports.begin(task)
            with reports.capture(task) as write:
                reports.command(task, task.command)
                write(b"partial")
                self.assertEqual((reports.path / task.log).read_bytes(), b"partial")
                write(b" line\n")
            reports.record(task, Outcome(Status.Passed, 0.3, "success", 0))
            reports.snapshot(finished=True)
            payload = json.loads((reports.path / "Results.json").read_text())
            self.assertEqual(payload["verdict"], "PASS")
            self.assertEqual(payload["tasks"][0]["result"]["return_code"], 0)
            self.assertIn(b"partial line", reports.transcript.read_bytes())
            self.assertEqual((root / "Latest.txt").read_text().strip(), other.path.name)

    def test_failure_blocks_dependents_but_not_independent_tasks(self):
        tasks = (Task("fail", "Host", "fails", "fail.log", (sys.executable, "-c", "raise SystemExit(9)")),
                 Task("blocked", "Host", "blocked", "blocked.log", requires=("fail",)),
                 Task("independent", "Host", "independent", "independent.log", (sys.executable, "-c", "print('ok')")))
        with tempfile.TemporaryDirectory() as directory, patch.object(Verify, "make_plan", return_value=tasks), patch("sys.stdout", new_callable=io.StringIO):
            self.assertEqual(Verify.main(["--mode", "All", "--plain", "--log-dir", directory]), 1)
            run = Path(directory) / (Path(directory) / "Latest.txt").read_text().strip()
            result = json.loads((run / "Results.json").read_text())
            self.assertEqual([entry["state"] for entry in result["tasks"]], ["FAIL", "SKIP", "PASS"])

    def test_boot_storage_is_private_and_command_uses_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "Output/Debug/AMD64/ESP"
            source.mkdir(parents=True)
            (source / "Kernel.elf").write_bytes(b"kernel")
            template = root / "Vars.fd"
            template.write_bytes(b"template")
            code = root / "Code.fd"
            toolchain = types.SimpleNamespace(Qemu=Path("/bin/true"), QemuAccelerator="kvm",
                                              OvmfCode=code, OvmfVariablesTemplate=template)
            guest = root / "Guest"
            with patch("Verification.Boot.Toolchain.Load", return_value=toolchain):
                command = boot_command(Boot("Debug", "Full", False, 0), root, guest)
            self.assertIn(f"file={guest / 'OVMF_VARS.fd'}", " ".join(command))
            self.assertIn(f"file=fat:rw:{guest / 'ESP'}", " ".join(command))
            self.assertNotIn("intel-iommu", " ".join(command))
            self.assertEqual(command[command.index("-display") + 1], "none")
            (guest / "OVMF_VARS.fd").write_bytes(b"changed")
            (guest / "ESP/Kernel.elf").write_bytes(b"changed")
            self.assertEqual(template.read_bytes(), b"template")
            self.assertEqual((source / "Kernel.elf").read_bytes(), b"kernel")

    def test_standalone_smoke_preserves_legacy_selection(self):
        with patch.object(Verify, "main", return_value=0) as verify:
            self.assertEqual(SmokeTest.main(["--without-iommu", "--skip-build", "--log", "test.log"]), 0)
            command = verify.call_args.args[0]
            self.assertIn("--skip-build", command)
            self.assertEqual(command[command.index("--iommu") + 1], "untranslated")
            self.assertEqual(command[command.index("--log") + 1], "test.log")

    def test_fake_boot_plan_reports_real_process_outcome(self):
        # Exercise the complete orchestration and streamed reports with a
        # controllable child instead of relying on QEMU being installed.
        boot = Boot("Debug", "Full", True, 0.08)
        task = Task("Boots/Test", "Boots", "test", "Boots/Test.log", boot=boot)
        transcript = "\n".join(required_markers("Full", True)) + "\n"
        command = (sys.executable, "-u", "-c", f"import signal; print({transcript!r},end='',flush=True); signal.pause()")
        with tempfile.TemporaryDirectory() as directory, patch.object(Verify, "make_plan", return_value=(task,)), patch.object(Verify, "boot_command", return_value=command), patch("sys.stdout", new_callable=io.StringIO):
            mirror = Path(directory) / "mirror.log"
            self.assertEqual(Verify.main(["--mode", "Smoke", "--plain", "--skip-build", "--log-dir", directory, "--log", str(mirror)]), 0)
            run = Path(directory) / (Path(directory) / "Latest.txt").read_text().strip()
            payload = json.loads((run / "Results.json").read_text())
            self.assertEqual(payload["verdict"], "PASS")
            self.assertEqual(payload["tasks"][0]["result"]["missing"], [])
            self.assertEqual(mirror.read_bytes(), (run / task.log).read_bytes())
            self.assertIn(COMPLETION.encode(), mirror.read_bytes())

    def test_console_plain_and_control_sanitization(self):
        stream = io.StringIO()
        console = Console(self.args(), 1, stream)
        task = Task("test", "Host", "bad\x1b[31m", "log")
        console.begin(task)
        console.progress(0.1, None)
        console.end(task, Outcome(Status.Passed, 0.1, "complete"), "log")
        self.assertNotIn("\x1b", stream.getvalue())
        self.assertIn("PASS", stream.getvalue())
        for width in range(1, 12):
            self.assertEqual(columns(fit("中文 filename", width)), width)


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

    def test_registered_sources_follow_component_ownership(self):
        for image in Images.ImageDescriptions("Full"):
            directory = ROOT / "User" / image.Directory
            self.assertTrue(Images._sources(directory), image.Name)
            self.assertTrue((ROOT / "User" / "Linker" / f"{image.Layout}.ld").is_file(), image.Name)
            self.assertEqual(directory.relative_to(ROOT / "User").parts[0], "Services" if image.Required else "Tests")
        for module in Images.ModuleDescriptions("Full"):
            directory = ROOT / "User" / module.Directory
            self.assertTrue(Images._sources(directory), module.Name)
            self.assertEqual(directory.relative_to(ROOT / "User").parts[:2], ("Tests", "Modules"))
        self.assertTrue((ROOT / "User/Modules/Linker.ld").is_file())

    def test_registered_linker_layouts_preserve_image_contracts(self):
        expected = {
            "FirstProgram": "Static", "ObjectTest": "Static",
            "CityExit": "FixedState", "CityFault": "FixedState", "CitySurvivor": "FixedState",
            "WaitTest": "FixedState", "SectionTest": "FixedState", "IPCTest": "FixedState",
            "ServiceClient": "FixedState", "SecurityProbe": "FixedState",
            "SystemService": "SystemService",
            "ModuleTest": "Dynamic", "ModuleRollbackTest": "Dynamic",
        }
        images = Images.ImageDescriptions()
        self.assertEqual({image.Name: image.Layout for image in images}, expected)
        for layout, section in (("FixedState", ".zos_state"), ("SystemService", ".zos_service_bootstrap")):
            script = (ROOT / "User" / "Linker" / f"{layout}.ld").read_text()
            self.assertIn("0x0000000040010000", script)
            self.assertIn("ASSERT(", script)
            self.assertIn(f"KEEP(*({section}))", script)
        dynamic = (ROOT / "User/Linker/Dynamic.ld").read_text()
        self.assertIn("PT_DYNAMIC", dynamic)
        self.assertIn(".rela.dyn", dynamic)
        with patch.object(Images, "NATIVE_IMAGES", (Images.NativeImage("Bad", "Tests/Bad", "Bad", Layout="Dynamic"),)):
            with self.assertRaises(ValueError):
                Images.ImageDescriptions()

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
