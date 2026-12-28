#!/usr/bin/env python3
"""Run host checks and the selected build/format/boot acceptance matrix."""
from __future__ import annotations

import argparse
import ast
import math
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host-only", action="store_true")
    parser.add_argument("--configuration", choices=("Debug", "Release"), nargs="+", default=["Debug", "Release"])
    parser.add_argument("--tests", choices=("Full", "Core"), nargs="+", default=["Full"])
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--cxx", help="host C++23 compiler command for policy tests")
    parser.add_argument("--skip-environment-check", action="store_true", help="explicitly use the current tools without validating pinned versions")
    args = parser.parse_args()
    if args.jobs < 1 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("jobs and finite timeout must be positive")
    def run(*arguments):
        print("+ " + " ".join(map(str, arguments)), flush=True)
        subprocess.run([str(argument) for argument in arguments], cwd=ROOT, check=True)
    try:
        for directory, children, files in os.walk(ROOT):
            children[:] = [name for name in children if name not in {".git", ".zos", "Output", "__pycache__"}]
            for name in files:
                path = Path(directory) / name
                if path.suffix == ".py" or path.name in {"SConstruct", "SConscript"}:
                    ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
        run("bash", "-n", ROOT / "Tools/SetupDevEnv.sh")
        run(sys.executable, ROOT / "Tools/Tests/Tooling.py")
        compiler = ["--cxx", args.cxx] if args.cxx else []
        run(sys.executable, ROOT / "Tools/TestSecurityPolicy.py", "--sanitize", *compiler)
        run(sys.executable, ROOT / "Tools/TestBootPackage.py", *compiler)
        run(sys.executable, ROOT / "Tools/TestDriverSelection.py", *compiler)        
        run(sys.executable, ROOT / "Tools/TestPciResources.py", *compiler)       
        if args.host_only:
            return 0
        if args.skip_environment_check:
            print("Environment version validation explicitly skipped; record the actual compiler versions with results.", flush=True)
        else:
            run(sys.executable, ROOT / "Tools/VerifyDevEnv.py")
        for configuration in dict.fromkeys(args.configuration):
            for tests in dict.fromkeys(args.tests):
                run(sys.executable, ROOT / "Build.py", "build", "verify", f"Configuration={configuration}", f"Tests={tests}", f"-j{args.jobs}")
                run(sys.executable, ROOT / "Tools/SmokeTest.py", "--skip-build", "--configuration", configuration, "--tests", tests, "--timeout", args.timeout)
                if tests == "Full":
                    run(sys.executable, ROOT / "Tools/SmokeTest.py", "--skip-build", "--configuration", configuration, "--tests", tests, "--timeout", args.timeout, "--without-iommu")
    except (OSError, SyntaxError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    print("PASS: selected acceptance matrix completed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
