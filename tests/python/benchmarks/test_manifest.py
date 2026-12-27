# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from dataclasses import replace
from pathlib import Path

import pytest
from unified_planning.model.contingent import ContingentProblem

from harness.manifest import Problem, add_source_arguments, load_manifest, load_problem

MANIFEST = """
[domains.safe]
dead_ends = false
[domains.risky]
dead_ends = true
[[problem]]
name = "files"
suite = "probes"
family = "risky"
domain = "files/domain.pddl"
problem = "files/problem.pddl"
solvable = true
expected = ["SOLVED_SATISFICING", "UNSOLVABLE_INCOMPLETELY"]
parses = false
[[problem]]
name = "built"
suite = "problems"
family = "safe"
builder = "module:function"
solvable = false
expected = ["UNSOLVABLE_INCOMPLETELY"]
small = true
"""


def test_problems_of_a_manifest(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    (tmp_path / "manifest.toml").write_text(MANIFEST)
    monkeypatch.chdir(tmp_path)
    files = Problem(
        name="files",
        suite="probes",
        family="risky",
        source=("--domain", f"{tmp_path}/files/domain.pddl", "--problem", f"{tmp_path}/files/problem.pddl"),
        solvable=True,
        dead_ends=True,
        expected=("SOLVED_SATISFICING", "UNSOLVABLE_INCOMPLETELY"),
        parses=False,
        small=False,
    )
    built = Problem(
        name="built",
        suite="problems",
        family="safe",
        source=("--builder", "module:function"),
        solvable=False,
        dead_ends=False,
        expected=("UNSOLVABLE_INCOMPLETELY",),
        parses=True,
        small=True,
    )
    assert load_manifest(Path()) == {"files": files, "built": built}


def test_a_plan_is_guaranteed_if_it_is_expected_and_there_are_no_dead_ends() -> None:
    problem = Problem("p", "problems", "family", (), True, False, ("TIMEOUT", "SOLVED_SATISFICING"), True)
    assert problem.guaranteed
    assert not replace(problem, dead_ends=True).guaranteed
    assert not replace(problem, expected=("UNSUPPORTED_PROBLEM",)).guaranteed


def built() -> ContingentProblem:
    return ContingentProblem("built")


def test_a_problem_is_loaded_from_its_source(tmp_path: Path) -> None:
    parser = argparse.ArgumentParser()
    add_source_arguments(parser)
    assert load_problem(parser.parse_args(["--builder", f"{__name__}:built"])) == built()
    (tmp_path / "domain.pddl").write_text("(define (domain empty) (:predicates (far)))")
    (tmp_path / "problem.pddl").write_text("(define (problem read) (:domain empty) (:init) (:goal (far)))")
    files = ["--domain", str(tmp_path / "domain.pddl"), "--problem", str(tmp_path / "problem.pddl")]
    assert load_problem(parser.parse_args(files)).name == "read"
