# SPDX-License-Identifier: GPL-3.0-or-later
"""The benchmark problems, as listed in `manifest.toml`."""

from __future__ import annotations

import argparse
import importlib
import tomllib
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from unified_planning.model.contingent import ContingentProblem

BENCHMARKS = Path(__file__).resolve().parent.parent


@dataclass(frozen=True)
class Problem:
    """One `[[problem]]` of the manifest, with the dead ends of its family. `source` says how to load it."""

    name: str
    suite: str
    family: str
    source: tuple[str, ...]
    solvable: bool
    dead_ends: bool
    expected: tuple[str, ...]
    parses: bool
    small: bool = False

    @property
    def guaranteed(self) -> bool:
        """Whether a planner that keeps the guarantee for solvable problems without dead ends finds a plan."""
        return self.solvable and not self.dead_ends and "SOLVED_SATISFICING" in self.expected


def load_manifest(benchmarks: Path = BENCHMARKS) -> dict[str, Problem]:
    """The problems of `benchmarks/manifest.toml` by name."""
    benchmarks = benchmarks.resolve()  # a run has a working directory of its own
    data = tomllib.loads((benchmarks / "manifest.toml").read_text())
    problems = {}
    for entry in data["problem"]:
        if "builder" in entry:
            source = ["--builder", entry["builder"]]
        else:
            source = ["--domain", f"{benchmarks / entry['domain']}", "--problem", f"{benchmarks / entry['problem']}"]
        problems[entry["name"]] = Problem(
            name=entry["name"],
            suite=entry["suite"],
            family=entry["family"],
            source=tuple(source),
            solvable=entry["solvable"],
            dead_ends=data["domains"][entry["family"]]["dead_ends"],
            expected=tuple(entry["expected"]),
            parses=entry.get("parses", True),
            small=entry.get("small", False),
        )
    return problems


def add_source_arguments(parser: argparse.ArgumentParser) -> None:
    """Add the options that a `Problem.source` consists of."""
    parser.add_argument("--domain", help="PDDL domain file")
    parser.add_argument("--problem", help="PDDL problem file")
    parser.add_argument("--builder", help="module:function that returns the problem, instead of PDDL files")


def load_problem(arguments: argparse.Namespace) -> ContingentProblem:
    if arguments.builder:
        module, function = arguments.builder.split(":")
        problem: ContingentProblem = getattr(importlib.import_module(module), function)()
        return problem
    from unified_planning.io import PDDLReader

    return PDDLReader().parse_problem(arguments.domain, arguments.problem)  # type: ignore[return-value]
