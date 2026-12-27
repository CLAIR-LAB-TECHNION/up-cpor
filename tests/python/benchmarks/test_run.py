# SPDX-License-Identifier: GPL-3.0-or-later
"""Complete runs by the driver: real processes, unified-planning and the validator, with a planner made up here."""

import json
import os
import subprocess
import sys
from dataclasses import replace
from pathlib import Path
from typing import Any

import pytest
from unified_planning.engines import PlanGenerationResult, PlanGenerationResultStatus

from harness import driver, plan_hashes
from harness.adapters import CSharpAdapter
from harness.manifest import BENCHMARKS, load_manifest
from harness.plan_graph import digest
from harness.run import _limited_memory

PLANNER = '''
import os
import unified_planning.environment
from unified_planning.engines import Engine, MetaEngine, PlanGenerationResult, PlanGenerationResultStatus as Status
from unified_planning.engines.results import LogLevel, LogMessage
from unified_planning.engines.mixins import OneshotPlannerMixin
from unified_planning.model import ProblemKind
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode

ENVIRONMENT = unified_planning.environment.GLOBAL_ENVIRONMENT  # as it is when the planner is imported


class CPORImpl(Engine, OneshotPlannerMixin):
    """Returns the action named by the parameter `plan` as the plan, or does what `fail` says."""

    def __init__(self, plan="reach", fail=None, random_seed=None):
        Engine.__init__(self)
        OneshotPlannerMixin.__init__(self)
        self.plan, self.fail, self.random_seed = plan, fail, random_seed

    name = "CPORPlanning"

    @staticmethod
    def supported_kind():
        return ProblemKind(["ACTION_BASED"])

    @staticmethod
    def supports(problem_kind):
        return problem_kind <= CPORImpl.supported_kind()

    def _solve(self, problem, heuristic=None, timeout=None, output_stream=None):
        if self.fail == "signal":
            os.abort()
        if self.fail == "memory":
            bytearray(2**40)
        if self.fail == "time" and timeout:
            return PlanGenerationResult(Status.TIMEOUT, None, self.name)
        if output_stream:
            output_stream.write("löst")
        metrics = {"seed": str(self.random_seed), "timeout": str(timeout), "checked": str(not self.skip_checks)}
        metrics |= {"engine": self.name, "environment": str(ENVIRONMENT is problem.environment)}
        root = ContingentPlanNode(ActionInstance(problem.action(self.plan)))
        messages = [LogMessage(LogLevel.INFO, "found")]
        return PlanGenerationResult(Status.SOLVED_SATISFICING, ContingentPlan(root), self.name, metrics, messages)


class CPORMetaEngineImpl(MetaEngine, OneshotPlannerMixin):
    """Like the earlier planners, it checks the kind itself and calls an unsupported problem unsolvable."""

    def __init__(self, *args, random_seed=None, **kwargs):
        MetaEngine.__init__(self, *args, **kwargs)
        OneshotPlannerMixin.__init__(self)

    name = "MetaCPORPlanning"

    @staticmethod
    def is_compatible_engine(engine):
        return engine.is_oneshot_planner()

    @staticmethod
    def _supported_kind(engine):
        return ProblemKind(["ACTION_BASED"])

    @staticmethod
    def _supports(problem_kind, engine):
        return False

    def _solve(self, problem, heuristic=None, timeout=None, output_stream=None):
        if not self._supports(problem.kind, self.engine):
            return PlanGenerationResult(Status.UNSOLVABLE_PROVEN, None, self.name)
        return CPORImpl()._solve(problem)


class SDRImpl(CPORImpl):
    name = "SDRPlanning"


class SDRMetaEngineImpl(CPORMetaEngineImpl):
    name = "MetaSDRPlanning"

    def _solve(self, problem, *options):
        return PlanGenerationResult(Status.TIMEOUT, None, self.name, {"wrapped": self.engine.name})
'''

DOMAIN = """(define (domain line) (:requirements :strips :contingent) (:predicates (far) (lit))
 (:action reach :parameters () :precondition () :effect (far))
 (:action stay :parameters () :precondition () :effect (lit)))"""
PROBLEM = "(define (problem line) (:domain line) (:init (unknown (lit))) (:goal (far)))"
MANIFEST = """
[domains.line]
dead_ends = false
[[problem]]
name = "line"
suite = "problems"
family = "line"
domain = "domain.pddl"
problem = "problem.pddl"
solvable = true
expected = ["SOLVED_SATISFICING"]
"""


@pytest.fixture(scope="module")
def folder(tmp_path_factory: pytest.TempPathFactory) -> Path:
    """A folder with the planner, the problem and the manifest."""
    folder = tmp_path_factory.mktemp("run")
    (folder / "planner" / "up_cpor").mkdir(parents=True)
    (folder / "planner" / "up_cpor" / "__init__.py").touch()
    (folder / "planner" / "up_cpor" / "engine.py").write_text(PLANNER)
    for name, content in {"domain.pddl": DOMAIN, "problem.pddl": PROBLEM, "manifest.toml": MANIFEST}.items():
        (folder / name).write_text(content)
    return folder


@pytest.fixture(scope="module")
def results(folder: Path) -> dict[str, dict[str, Any]]:
    """The result of each configuration with its last seed, and the verdict on its plan."""
    arguments = {
        "plain": ["--timeout", "2.5", "--output-stream", "stream.txt"],
        "invalid": ["--param", "plan=stay", "--no-support-check"],
        "signal": ["--param", "fail=signal"],
        "memory": ["--param", "fail=memory", "--memory-gb", "4"],
        "baseline": ["--adapter", "baseline", "--no-support-check"],
        "csharp": ["--adapter", "csharp"],
        "meta-sdr": ["--engine", "MetaSDRPlanning[pyperplan]"],
        "sdr": ["--engine", "SDRPlanning"],
    }
    tables = [
        f"[{name}]\narguments = {[*options, '--package-dir', '$PLANNER_DIR']}" for name, options in arguments.items()
    ]
    tables.append("seeds = 2")  # of the last configuration
    (folder / "configurations.toml").write_text("\n".join(tables))
    command = ["results", *arguments, "--benchmarks", ".", "--configuration-file", "configurations.toml"]
    command += ["--problems", "line"]
    with pytest.MonkeyPatch.context() as patch:
        patch.chdir(folder)
        patch.setenv("PLANNER_DIR", str(folder / "planner"))
        patch.setattr(sys, "argv", ["driver", *command])
        driver.main()
    found = {}
    for name in arguments:
        run = folder / "results" / name / "line" / ("seed1" if name == "sdr" else "seed0")
        verdict = run / "verdict.json"
        found[name] = json.loads((run / "run.json").read_text())
        found[name]["verdict"] = json.loads(verdict.read_text())["result"] if verdict.exists() else None
    return found


def test_solved_run(results: dict[str, dict[str, Any]]) -> None:
    run = results["plain"]
    assert (run["status"], run["set_by"], run["error"], run["verdict"]) == (
        "SOLVED_SATISFICING",
        "planner",
        None,
        "valid",
    )
    assert run["plan"] == [{"action": "reach", "parameters": [], "edges": []}]
    asked = {"seed": "0", "timeout": "2.5", "checked": "True", "engine": "CPORPlanning"}
    assert run["metrics"] == asked | {"environment": "True"}  # importing the planner did not have to make it
    assert run["log_messages"] == ["found"]
    assert run["declared_supported"] is False
    assert run["output_stream_bytes"] == len("löst".encode())
    phases = run["phases"]
    assert {"import_planner", "parse", "engine_setup", "solve", "total"} <= phases.keys()
    assert min(phases.values()) > 0
    assert sum(phases.values()) - phases["total"] <= phases["total"] <= run["wall_seconds"]
    assert run["peak_rss_mb"] > 10


def test_invalid_plan_without_the_support_check(results: dict[str, dict[str, Any]]) -> None:
    assert (results["invalid"]["verdict"], results["invalid"]["metrics"]["checked"]) == ("invalid", "False")


def test_seed_and_engine(results: dict[str, dict[str, Any]]) -> None:
    assert (results["sdr"]["metrics"]["engine"], results["sdr"]["metrics"]["seed"]) == ("SDRPlanning", "1")
    assert (results["meta-sdr"]["status"], results["meta-sdr"]["metrics"]) == ("TIMEOUT", {"wrapped": "Pyperplan"})


def test_failures(results: dict[str, dict[str, Any]]) -> None:
    assert (results["signal"]["status"], results["signal"]["returncode"]) == ("CRASH", -6)
    assert results["signal"]["declared_supported"] is False
    assert (results["memory"]["status"], results["memory"]["error"]) == ("EXCEPTION", "MemoryError: ")
    assert "in _solve" in results["memory"]["traceback"]


def test_earlier_planners(results: dict[str, dict[str, Any]]) -> None:
    assert (results["baseline"]["status"], results["baseline"]["verdict"]) == ("SOLVED_SATISFICING", "valid")
    assert (results["csharp"]["status"], results["csharp"]["set_by"]) == ("UNSUPPORTED_PROBLEM", "planner")


def test_only_unsolvable_and_unsupported_together_mean_rejected_by_the_original_planner() -> None:
    def status(reported: PlanGenerationResultStatus, declared_supported: bool) -> str:
        return CSharpAdapter(None, None).status(PlanGenerationResult(reported, None, "planner"), declared_supported)

    assert status(PlanGenerationResultStatus.UNSOLVABLE_PROVEN, True) == "UNSOLVABLE_PROVEN"
    assert status(PlanGenerationResultStatus.TIMEOUT, False) == "TIMEOUT"


def test_what_is_measured_as_the_import_of_the_planner(folder: Path) -> None:
    """unified-planning is not imported with the program, and `load` imports the planner that is asked for."""
    (folder / "elsewhere" / "up_cpor").mkdir(parents=True)
    (folder / "elsewhere" / "up_cpor" / "__init__.py").touch()
    code = """
import sys
import harness.run
assert "unified_planning" not in sys.modules
harness.run.ADAPTERS["package"](None, sys.argv[1]).load()
assert sys.modules["up_cpor.engine"].__file__.startswith(sys.argv[1])
"""
    command = [sys.executable, "-c", code, str(folder / "planner")]
    subprocess.run(command, cwd=folder / "elsewhere", env=os.environ | {"PYTHONPATH": str(BENCHMARKS)}, check=True)


def test_memory_limit_is_for_what_is_added_in_the_context() -> None:
    with _limited_memory(0.5):
        bytes(450 * 2**20)  # takes only address space, because nothing is written to it
        with pytest.raises(MemoryError):
            bytes(550 * 2**20)
    bytes(550 * 2**20)


def test_plans_of_two_platforms(
    folder: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    line = load_manifest(folder)["line"]
    no_input = replace(line, name="no input", parses=False)
    no_plan = replace(line, name="no plan", expected=("MEMOUT",))
    late = replace(line, name="late", source=(*line.source, "--param", "fail=time"))
    monkeypatch.setattr(plan_hashes, "load_manifest", lambda: {p.name: p for p in (line, no_input, no_plan, late)})
    monkeypatch.setenv("PYTHONPATH", str(folder / "planner"))
    here, there = folder / "here.json", folder / "there.json"

    def main(*arguments: str) -> None:
        monkeypatch.setattr(sys, "argv", ["plan_hashes", *arguments])
        plan_hashes.main()

    main("write", str(here))
    plan = digest([{"action": "reach", "parameters": [], "edges": []}])
    assert json.loads(here.read_text()) == {"line": plan, "late": "TIMEOUT"}
    there.write_text(json.dumps({"line": plan, "late": plan}))
    main("compare", str(there), str(there))
    assert "2 problems, not compared because of the time limit: none" in capsys.readouterr().out
    for files in ((here, there), (there, here)):
        main("compare", *map(str, files))
        assert "time limit: late" in capsys.readouterr().out
    there.write_text(json.dumps({"line": "another plan", "late": plan}))
    with pytest.raises(SystemExit, match="different or missing plans: line"):
        main("compare", str(here), str(there))


def test_every_difference_between_two_files_of_hashes_is_found() -> None:
    both = {"same": "a", "late twice": "TIMEOUT"}
    here = both | {"other plan": "a", "no plan": "a", "late": "a", "only here": "a", "late, only here": "TIMEOUT"}
    there = {"late": "TIMEOUT", "no plan": "UNSOLVABLE_INCOMPLETELY", "other plan": "b"} | both
    different = ["late, only here", "no plan", "only here", "other plan"]
    assert plan_hashes.compare(here, there) == plan_hashes.compare(there, here) == different


def test_hashes_of_a_planner_that_fails(folder: Path, tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    (tmp_path / "up_cpor").mkdir()
    (tmp_path / "up_cpor" / "__init__.py").touch()
    monkeypatch.setenv("PYTHONPATH", str(tmp_path))
    with pytest.raises(RuntimeError, match=r"line: EXCEPTION ModuleNotFoundError: No module named 'up_cpor.engine'"):
        plan_hashes.write(tmp_path / "plans.json", load_manifest(folder).values())
