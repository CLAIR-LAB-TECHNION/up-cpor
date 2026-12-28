# SPDX-License-Identifier: GPL-3.0-or-later
"""The benchmark problems through unified-planning, offline and online, against what the manifest expects."""

import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from typing import Any

import pytest
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.environment import Environment
from unified_planning.io import PDDLReader
from unified_planning.model.contingent import SimulatedExecutionEnvironment

from end_to_end.executions import MAX_STEPS, execute, initial_worlds, load
from harness.manifest import load_manifest
from harness.plan_graph import PlanGraph
from harness.validator import validate
from up_cpor import _core
from up_cpor.engine import DEFAULT_COMPONENTS, ActionSelectionError, CPORImpl, SDRImpl
from up_cpor.simulator import SDRSimulator

pytestmark = pytest.mark.filterwarnings("ignore:We cannot establish")
MANIFEST = load_manifest()


def test_offline(problem_name, components):
    problem = load(problem_name)
    result: Any = CPORImpl(_components=components).solve(problem)
    assert result.status.name in MANIFEST[problem_name].expected, result.log_messages
    assert (result.plan is not None) == (result.status == Status.SOLVED_SATISFICING)
    if result.plan is not None:
        verdict = validate(problem, result.plan)
        assert verdict.result == "valid", verdict
        assert str(result.plan).startswith("ContingentPlan")


def test_online(problem_name, components):
    """In every initial world, or in five of them if there are many: only applicable actions, and the goal is reached,
    except where there are dead ends; there the planner may also stop and say so."""
    entry = MANIFEST[problem_name]
    problem = load(problem_name)
    if entry.expected == ("UNSUPPORTED_PROBLEM",):
        with pytest.raises(ActionSelectionError) as error:
            SDRImpl(problem)
        assert error.value.status == Status.UNSUPPORTED_PROBLEM
        return
    if entry.small:
        environments = (SDRSimulator(problem, world=world) for world in initial_worlds(problem))
    else:
        environments = (SDRSimulator(problem, seed) for seed in range(5))
    for environment in environments:
        with SDRImpl(problem, _components=components) as planner:
            try:
                execute(planner, environment, MAX_STEPS[problem_name])
            except ActionSelectionError as error:
                assert error.status == Status.UNSOLVABLE_INCOMPLETELY, error
                assert not entry.guaranteed, error


@pytest.mark.parametrize(
    "name", ["unix1", "blocks2", "doors5", "colorballs2-2", "localize5", "wumpus05", "elog", "keys", "rocks"]
)
def test_online_in_the_environment_of_unified_planning(name):
    problem = load(name)
    for _ in range(3):
        execute(SDRImpl(problem), SimulatedExecutionEnvironment(problem), MAX_STEPS[name])


def test_a_plan_starts_with_an_observation_where_nothing_else_is_possible():
    """In blocks3 no move is known to be possible at the start."""
    result: Any = CPORImpl().solve(load("blocks3"))
    root = result.plan.root_node
    assert root.action_instance.action.name.startswith("sense")
    assert len(root.children) == 2


@pytest.mark.parametrize("name", ["blocks2", "blocks3", "blocks7", "doors5", "colorballs2-2", "wumpus05"])
def test_reuse_makes_plans_smaller(name):
    problem = load(name)
    results: list[Any] = [CPORImpl(reuse=reuse).solve(problem) for reuse in (True, False)]
    assert [validate(problem, result.plan).result for result in results] == ["valid", "valid"]
    with_reuse, without = (len(PlanGraph.from_plan(result.plan).nodes) for result in results)
    assert with_reuse < without


def test_wumpus_with_many_seeds():
    """The plans need conclusions from several observations. A wrong reuse of nodes shows in them."""
    problem = load("wumpus05")
    for seed in range(20):
        result: Any = CPORImpl(random_seed=seed).solve(problem)
        assert validate(problem, result.plan).result == "valid", seed


def test_a_problem_with_action_costs_is_solved_without_its_metric():
    problem = load("p37_action_costs")
    assert CPORImpl().solve(problem).status == Status.UNSUPPORTED_PROBLEM
    problem.clear_quality_metrics()
    result: Any = CPORImpl().solve(problem)
    assert validate(problem, result.plan).result == "valid"


def test_a_large_plan_stays_compact():
    """doors15 has 15**7 initial states. The size depends on the seed: 939 to 1285 nodes with the seeds 0 to 23."""
    result: Any = CPORImpl().solve(load("doors15"))
    assert len(PlanGraph.from_plan(result.plan).nodes) < 1200
    start = time.monotonic()
    assert str(result.plan).count("\n") > 1000
    assert hash(result.plan) == hash(result.plan)
    assert time.monotonic() - start < 1


def test_a_time_limit_below_the_time_for_grounding():
    problem = load("blocks7")
    start = time.monotonic()
    result = CPORImpl().solve(problem, timeout=0.001)
    assert (result.status, result.plan, result.metrics["stage"]) == (Status.TIMEOUT, None, "grounding")
    assert time.monotonic() - start < 2


@pytest.mark.parametrize("limit", [1, 5, 20])
@pytest.mark.parametrize("name", ["doors15", "wumpus10"])
def test_time_limits_on_large_problems(name, limit, request):
    if not request.config.getoption("--all-problems"):
        pytest.skip("takes long")
    problem = load(name)
    start = time.monotonic()
    result = CPORImpl(reuse=False).solve(problem, timeout=limit)
    assert result.status == Status.TIMEOUT
    assert time.monotonic() - start < limit + 5


class Meeting(_core.ClassicalPlanner):
    """Plans with FF, the first time only after another thread has come as far."""

    def __init__(self, barrier: threading.Barrier):
        super().__init__()
        self.barrier: threading.Barrier | None = barrier

    def solve(self, task: Any, deadline: Any) -> Any:
        if self.barrier:
            self.barrier.wait(timeout=30)
            self.barrier = None
        return DEFAULT_COMPONENTS.classical_planner.solve(task, deadline)


def test_solves_in_two_threads():
    """They overlap. An environment of unified-planning is for one thread, so every problem has its own."""
    sources = [MANIFEST[name].source for name in ("doors7", "colorballs2-2")]
    problems: list[Any] = [PDDLReader(Environment()).parse_problem(*source[1::2]) for source in sources]
    alone: list[Any] = [CPORImpl().solve(problem).plan for problem in problems]
    assert None not in alone
    barrier = threading.Barrier(2)

    def plans(problem: Any) -> list[str]:
        planner = CPORImpl(_components=DEFAULT_COMPONENTS._replace(classical_planner=Meeting(barrier)))
        return [str(planner.solve(problem).plan) for _ in range(3)]

    with ThreadPoolExecutor(2) as pool:
        assert [*pool.map(plans, problems)] == [[str(plan)] * 3 for plan in alone]


def test_earlier_solves_in_the_same_process_do_not_change_a_plan():
    script = "from end_to_end.executions import *; from up_cpor.engine import *; "
    script += "print(CPORImpl().solve(load('doors5')).plan)"
    command = [sys.executable, "-c", f"import sys; sys.path[:] = {sys.path!r}; {script}"]
    alone = subprocess.run(command, capture_output=True, text=True, check=True).stdout
    for name in ("blocks2", "blocks3", "blocks7", "colorballs2-2", "doors5"):
        plan = CPORImpl().solve(load(name)).plan
    assert f"{plan}\n" == alone
