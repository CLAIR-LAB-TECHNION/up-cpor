# SPDX-License-Identifier: GPL-3.0-or-later
"""How each planner is loaded and called through unified-planning.

Everything that must not count as loading the planner is imported inside the functions.
"""

from __future__ import annotations

import hashlib
import importlib
import sys
from pathlib import Path
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from unified_planning.engines import Engine, PlanGenerationResult

ENGINES = {"CPORPlanning": "CPORImpl", "SDRPlanning": "SDRImpl"}
META_ENGINES = {"MetaCPORPlanning": "CPORMetaEngineImpl", "MetaSDRPlanning": "SDRMetaEngineImpl"}


class PackageAdapter:
    """The installed `up_cpor` package."""

    default_engine = "CPORPlanning"

    def __init__(self, engine: str | None, package_dir: str | None) -> None:
        self.engine = engine or self.default_engine
        self.package_dir = package_dir

    def load(self) -> None:
        """Import the planner. A `package_dir` takes precedence over an installed package."""
        if self.package_dir:
            sys.path.insert(0, self.package_dir)
        importlib.import_module("up_cpor.engine")

    def version(self) -> str:
        """A hash of the files of the loaded package, because commits do not change its version number."""
        [folder] = map(Path, sys.modules["up_cpor"].__path__)
        files = (path for path in sorted(folder.rglob("*")) if path.is_file() and path.parent.name != "__pycache__")
        return hashlib.sha256(b"".join(path.read_bytes() for path in files)).hexdigest()

    def planner(self, parameters: dict[str, Any], support_check: bool) -> Engine:
        from unified_planning.environment import get_environment

        factory = get_environment().factory
        name, is_meta, _ = self.engine.partition("[")
        if is_meta:
            factory.add_meta_engine(name, "up_cpor.engine", META_ENGINES[name])
        else:
            factory.add_engine(name, "up_cpor.engine", ENGINES[name])
        planner = factory.OneshotPlanner(name=self.engine, params=parameters)
        planner.skip_checks = not support_check
        return planner

    def status(self, result: PlanGenerationResult, declared_supported: bool) -> str:
        """The status that the planner reported."""
        return result.status.name


class BaselineAdapter(PackageAdapter):
    """A checkout of the native planner that this package replaces, given by its `package_dir`."""

    default_engine = "MetaCPORPlanning[pyperplan]"

    def planner(self, parameters: dict[str, Any], support_check: bool) -> Engine:
        if not support_check:  # its engine repeats the check whatever `skip_checks` says
            engine = importlib.import_module("up_cpor.engine").CPORMetaEngineImpl
            engine._supports = staticmethod(lambda problem_kind, wrapped: True)
        return super().planner(parameters, support_check)


class CSharpAdapter(BaselineAdapter):
    """The original C# planner, installed in an environment of its own."""

    def status(self, result: PlanGenerationResult, declared_supported: bool) -> str:
        """The reported status, except that this planner calls a problem of an unsupported kind unsolvable."""
        status = super().status(result, declared_supported)
        return "UNSUPPORTED_PROBLEM" if status == "UNSOLVABLE_PROVEN" and not declared_supported else status


ADAPTERS = {"package": PackageAdapter, "baseline": BaselineAdapter, "csharp": CSharpAdapter}
