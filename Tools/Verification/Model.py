"""Execution contracts shared by the verification planner, runner and reports."""
from __future__ import annotations

from dataclasses import dataclass
from enum import Enum


class Status(str, Enum):
    Passed = "PASS"
    Failed = "FAIL"
    Timeout = "TIME"
    Skipped = "SKIP"
    Cancelled = "STOP"


@dataclass(frozen=True, slots=True)
class Boot:
    configuration: str
    profile: str
    iommu: bool
    observation: float

    @property
    def name(self) -> str:
        return f"{self.configuration}-{self.profile}" + (
            ("-VTd" if self.iommu else "-Untranslated") if self.profile == "Full" else "")


@dataclass(frozen=True, slots=True)
class Task:
    key: str
    section: str
    name: str
    log: str
    command: tuple[str, ...] = ()
    requires: tuple[str, ...] = ()
    boot: Boot | None = None


@dataclass(frozen=True, slots=True)
class Outcome:
    status: Status
    seconds: float
    reason: str
    return_code: int | None = None
    observed: tuple[str, ...] = ()
    missing: tuple[str, ...] = ()
