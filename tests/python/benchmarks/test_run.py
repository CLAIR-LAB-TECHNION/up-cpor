# SPDX-License-Identifier: GPL-3.0-or-later
"""Complete runs by the driver: real processes, unified-planning and the validator, with a planner made up here."""

import json
import os
import subprocess
import sys
import threading
from collections.abc import Callable
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace
from typing import Any

import pytest
from unified_planning.engines import PlanGenerationResult, PlanGenerationResultStatus
from unified_planning.environment import get_environment
from unified_planning.plans import ContingentPlan

from harness import driver, plan_hashes, run
from harness.adapters import ADAPTERS, CSharpAdapter, PackageAdapter
from harness.manifest import BENCHMARKS, load_manifest
from harness.plan_graph import digest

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
        messages = [LogMessage(LogLevel.INFO, text) for text in ("found", "done")]
        return PlanGenerationResult(Status.SOLVED_SATISFICING, ContingentPlan(root), self.name, metrics, messages)


class CPORMetaEngineImpl(MetaEngine, OneshotPlannerMixin):
    """Like the earlier planners, it checks the kind itself and calls an unsupported problem unsolvable."""

    def __init__(self, *args, random_seed=None, **kwargs):
        MetaEngine.__init__(self, *args, **kwargs)
        OneshotPlannerMixin.__init__(self)
        self.random_seed = random_seed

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
        metrics = {"wrapped": self.engine.name, "seed": str(self.random_seed), "checked": str(not self.skip_checks)}
        return PlanGenerationResult(Status.TIMEOUT, None, self.name, metrics)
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
        "meta-sdr": ["--engine", "MetaSDRPlanning[pyperplan]", "--param", "random_seed=7", "--no-support-check"],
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
    assert run["log_messages"] == ["found", "done"]
    assert run["declared_supported"] is False
    assert run["output_stream_bytes"] == len("löst".encode())
    phases = run["phases"]
    assert {"import_planner", "parse", "engine_setup", "solve", "total"} <= phases.keys()
    assert min(phases.values()) > 0
    assert sum(phases.values()) - phases["total"] <= phases["total"] <= run["wall_seconds"]
    assert run["peak_rss_mb"] > 10


def test_invalid_plan_without_the_support_check(results: dict[str, dict[str, Any]]) -> None:
    assert (results["invalid"]["verdict"], results["invalid"]["metrics"]["checked"]) == ("invalid", "False")
    assert results["invalid"]["declared_supported"] is False


def test_seed_and_engine(results: dict[str, dict[str, Any]]) -> None:
    assert (results["sdr"]["metrics"]["engine"], results["sdr"]["metrics"]["seed"]) == ("SDRPlanning", "1")
    assert results["meta-sdr"]["status"] == "TIMEOUT"
    assert results["meta-sdr"]["metrics"] == {"wrapped": "Pyperplan", "seed": "7", "checked": "False"}


def test_failures(results: dict[str, dict[str, Any]]) -> None:
    assert (results["signal"]["status"], results["signal"]["returncode"]) == ("CRASH", -6)
    assert results["signal"]["declared_supported"] is False
    assert results["signal"]["planner"] == results["memory"]["planner"] == results["plain"]["planner"]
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


def test_version_of_the_planner_changes_with_its_files(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setitem(sys.modules, "up_cpor", SimpleNamespace(__path__=[str(tmp_path)]))
    for folder in ("__pycache__", "native"):
        (tmp_path / folder).mkdir()
    versions = []
    for file in ("engine.py", "native/core.so", "__pycache__/engine.pyc", "native/core.so"):
        with (tmp_path / file).open("a") as stream:
            stream.write("x")
        versions.append(PackageAdapter(None, None).version())
    assert versions[1] == versions[2]
    assert len(set(versions)) == 3


def test_memory_limit_is_for_what_is_added_in_the_context() -> None:
    fitting = []
    with pytest.raises(MemoryError), run._limited_memory(0.5):
        for size in (490, 550):
            bytes(size * 2**20)  # takes only address space, because nothing is written to it
            fitting.append(size)
    assert fitting == [490]
    bytes(550 * 2**20)


def test_phases_are_measured_in_wall_time(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(run, "time", SimpleNamespace(perf_counter=iter([10.0, 12.5]).__next__))
    phases: dict[str, float] = {}
    with run._timed(phases, "solve"):
        pass
    assert phases == {"solve": 2.5}


@pytest.fixture
def solved(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Callable[..., dict[str, Any]]:
    """Runs the program in this process with a function that solves, and returns its result and the parameters."""

    def solved(solve: Callable[..., Any], *options: str) -> dict[str, Any]:
        out = tmp_path / "result.json"
        parameters: dict[str, Any] = {}
        planner = SimpleNamespace(supports=lambda kind: True, solve=solve)
        adapter = SimpleNamespace(
            load=lambda: None,
            version=lambda: "1f",
            planner=lambda given, support_check: parameters.update(given) or planner,
            status=lambda answer, supported: answer.status.name,
        )
        environment = get_environment()
        monkeypatch.setattr(environment, "credits_stream", environment.credits_stream)  # is restored after the test
        monkeypatch.setitem(ADAPTERS, "package", lambda engine, package_dir: adapter)
        monkeypatch.setattr(run, "load_problem", lambda arguments: SimpleNamespace(kind=None))
        monkeypatch.setattr(sys, "argv", ["run", "--out", str(out), *options])
        run.main()
        return json.loads(out.read_text()) | {"parameters": parameters}

    return solved


def answer(plan: Any) -> PlanGenerationResult:
    return PlanGenerationResult(PlanGenerationResultStatus.SOLVED_SATISFICING, plan, "planner")


def test_plan_without_actions_is_a_plan(solved: Callable[..., dict[str, Any]]) -> None:
    result = solved(lambda *_, **options: answer(ContingentPlan(None)))
    assert (result["status"], result["plan"]) == ("SOLVED_SATISFICING", [])


def test_values_of_parameters(solved: Callable[..., dict[str, Any]]) -> None:
    given = ["reuse=false", "sample_size=3", "heuristic=blind", "options=a=b", "sample_size=4", "random_seed=5"]
    options = [option for parameter in given for option in ("--param", parameter)]
    parameters = {"reuse": False, "sample_size": 4, "heuristic": "blind", "options": "a=b", "random_seed": 5}
    assert solved(lambda *_, **options: answer(None), "--seed", "1", *options)["parameters"] == parameters


def test_planner_that_ends_the_process_is_an_exception(solved: Callable[..., dict[str, Any]]) -> None:
    result = solved(lambda *_, **options: sys.exit(3))
    assert (result["status"], result["set_by"], result["error"]) == ("EXCEPTION", "harness", "SystemExit: 3")
    assert "solve" in result["phases"]


def test_answer_that_is_no_plan_is_an_exception(solved: Callable[..., dict[str, Any]]) -> None:
    result = solved(lambda *_, **options: answer("no plan"))
    assert (result["status"], result["set_by"], result["plan"]) == ("EXCEPTION", "harness", None)


def test_plans_of_two_platforms(
    folder: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    line = load_manifest(folder)["line"]
    no_input = replace(line, name="no input", parses=False)
    no_plan = replace(line, name="no plan", expected=("MEMOUT",))
    late = replace(
        line,
        name="late",
        source=(*line.source, "--param", "fail=time"),
        dead_ends=True,
        expected=("SOLVED_SATISFICING", "UNSOLVABLE_INCOMPLETELY"),
    )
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
    monkeypatch.setattr(plan_hashes, "load_manifest", lambda: {"line": line, "late": replace(late, small=True)})
    with pytest.raises(SystemExit, match=r"small problems reached the time limit: late$"):
        main("compare", str(there), str(here))
    there.write_text(json.dumps({"line": "another plan", "late": plan, "only there": plan}))
    with pytest.raises(SystemExit, match=r"different or missing plans: line, only there$"):
        main("compare", str(here), str(there))


def test_every_difference_between_two_files_of_hashes_is_found() -> None:
    both = {"same": "a", "late twice": "TIMEOUT"}
    here = both | {"other plan": "a", "no plan": "a", "late": "a", "only here": "a", "late, only here": "TIMEOUT"}
    there = {"late": "TIMEOUT", "no plan": "UNSOLVABLE_INCOMPLETELY", "other plan": "b"} | both
    different = ["late, only here", "no plan", "only here", "other plan"]
    assert plan_hashes.compare(here, there) == plan_hashes.compare(there, here) == different


def test_outcomes_are_written_for_their_problems(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    line = load_manifest()["blocks2"]
    solved, given_up = (replace(line, name=name, source=(name,)) for name in ("solved", "given up"))
    given_up = replace(given_up, suite="extra", expected=("SOLVED_SATISFICING", "UNSOLVABLE_INCOMPLETELY"))
    plan = [{"action": "reach", "parameters": [], "edges": []}]
    second_has_ended = threading.Event()

    def run(command: list[str], **options: Any) -> None:
        assert command[4:6] == ["--timeout", "60"]
        result: dict[str, Any] = {"status": "SOLVED_SATISFICING", "error": None, "plan": plan}
        if command[3] == "given up":
            result |= {"status": "UNSOLVABLE_INCOMPLETELY", "plan": None}
            second_has_ended.set()
        second_has_ended.wait(1)
        Path(command[-1]).write_text(json.dumps(result))

    monkeypatch.setattr(os, "cpu_count", lambda: 2)
    monkeypatch.setattr(subprocess, "run", run)
    file = tmp_path / "plans.json"
    plan_hashes.write(file, [solved, given_up])
    assert json.loads(file.read_text()) == {"solved": digest(plan), "given up": "UNSOLVABLE_INCOMPLETELY"}
    with pytest.raises(RuntimeError, match="given up: UNSOLVABLE_INCOMPLETELY"):
        plan_hashes.write(file, [replace(given_up, expected=solved.expected)])


def test_hashes_of_a_planner_that_fails(folder: Path, tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    (tmp_path / "up_cpor").mkdir()
    (tmp_path / "up_cpor" / "__init__.py").touch()
    monkeypatch.setenv("PYTHONPATH", str(tmp_path))
    with pytest.raises(RuntimeError, match=r"line: EXCEPTION ModuleNotFoundError: No module named 'up_cpor.engine'"):
        plan_hashes.write(tmp_path / "plans.json", load_manifest(folder).values())
