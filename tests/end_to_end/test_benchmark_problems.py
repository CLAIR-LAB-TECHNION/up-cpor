# SPDX-License-Identifier: GPL-3.0-or-later
"""The benchmark problems through unified-planning, offline and online, against what the manifest expects."""

import subprocess
import sys
import time
from typing import Any

import pytest
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.model.contingent import SimulatedExecutionEnvironment

from end_to_end.executions import MAX_STEPS, execute, initial_worlds, load
from harness.manifest import load_manifest
from harness.plan_graph import PlanGraph
from harness.validator import validate
from up_cpor.engine import ActionSelectionError, CPORImpl, SDRImpl
from up_cpor.simulator import SDRSimulator

pytestmark = pytest.mark.filterwarnings("ignore:We cannot establish")
MANIFEST = load_manifest()


def test_offline(problem_name, components):
    problem = load(problem_name)
    result: Any = CPORImpl(_components=components).solve(problem)
    assert result.status.name in MANIFEST[problem_name].expected, result.log_messages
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
    """Only blocks2 and blocks3 are too small for that."""
    problem = load(name)
    results: list[Any] = [CPORImpl(reuse=reuse).solve(problem) for reuse in (True, False)]
    assert [validate(problem, result.plan).result for result in results] == ["valid", "valid"]
    with_reuse, without = (len(PlanGraph.from_plan(result.plan).nodes) for result in results)
    assert with_reuse < without or (with_reuse == without and name in ("blocks2", "blocks3"))


def test_a_large_plan_stays_compact():
    """doors15 has 15**7 initial states."""
    result: Any = CPORImpl(random_seed=1).solve(load("doors15"))
    assert len(PlanGraph.from_plan(result.plan).nodes) < 1200


def test_a_time_limit_below_the_time_for_grounding():
    problem = load("blocks7")
    start = time.monotonic()
    result = CPORImpl().solve(problem, timeout=0.001)
    assert (result.status, result.plan) == (Status.TIMEOUT, None)
    assert time.monotonic() - start < 2


def test_earlier_solves_in_the_same_process_do_not_change_a_plan():
    script = "from end_to_end.executions import *; from up_cpor.engine import *; "
    script += "print(CPORImpl().solve(load('doors5')).plan)"
    command = [sys.executable, "-c", f"import sys; sys.path[:] = {sys.path!r}; {script}"]
    alone = subprocess.run(command, capture_output=True, text=True, check=True).stdout
    for name in ("blocks2", "blocks3", "blocks7", "colorballs2-2", "doors5"):
        plan = CPORImpl().solve(load(name)).plan
    assert f"{plan}\n" == alone
