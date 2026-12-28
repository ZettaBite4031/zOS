#!/usr/bin/env python3
"""Standalone compatibility entry point for one completion-driven headless boot."""
from __future__ import annotations

import argparse
from pathlib import Path

import Verify


def main(arguments: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--configuration", choices=("Debug", "Release"), default="Debug")
    parser.add_argument("--tests", choices=("Full", "Core"), default="Full")
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--settle", type=float, default=2.0)
    parser.add_argument("--log", type=Path, help="also write the complete boot log to this path")
    parser.add_argument("--log-dir", type=Path)
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--without-iommu", action="store_true")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--plain", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--no-color", action="store_true")
    args = parser.parse_args(arguments)
    command = ["--mode", "Smoke", "--configuration", args.configuration, "--tests", args.tests,
               "--timeout", str(args.timeout), "--settle", str(args.settle), "--jobs", str(args.jobs),
               "--skip-environment-check"]
    if args.without_iommu:
        command += ["--iommu", "untranslated"]
    if args.log:
        command += ["--log", str(args.log)]
    if args.log_dir:
        command += ["--log-dir", str(args.log_dir)]
    for flag in ("skip_build", "plain", "verbose", "no_color"):
        if getattr(args, flag):
            command.append("--" + flag.replace("_", "-"))
    return Verify.main(command)


if __name__ == "__main__":
    raise SystemExit(main())
