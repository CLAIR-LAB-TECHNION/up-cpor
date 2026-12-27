# SPDX-License-Identifier: GPL-3.0-or-later
"""The meta-engines over the classical planners that are installed for unified-planning, on benchmark problems and on
random ones."""

from typing import Any
from unittest.mock import patch

import pytest

from end_to_end.executions import MAX_STEPS, execute, load
from end_to_end.random_problems import solvable_problem
from harness.validator import validate
from up_cpor.engine import CPORMetaEngineImpl, SDRMetaEngineImpl
from up_cpor.simulator import SDRSimulator

pytestmark = pytest.mark.engines
QUICK: list[str | int] = ["blocks2", "wumpus05", 180]  # a number is the seed of a random problem
PROBLEMS = [*QUICK, "blocks3", "blocks7", "colorballs2-2", "doors5", "doors15", "unix1", 10, 21]
CASES = [(engine, name) for engine in ("fast-downward", "enhsp", "tamer", "pyperplan") for name in PROBLEMS]
CASES.append(("enhsp", "localize5"))  # it has too many conditional effects for the others


@pytest.mark.parametrize(("engine", "name"), CASES)
def test_plans_and_executions(engine, name, request):
    """The plans are right, and the given engine makes all classical plans for them."""
    if name not in QUICK and not request.config.getoption("--all-problems"):
        pytest.skip("takes long")
    problem: Any = solvable_problem(name) if isinstance(name, int) else load(name)
    factory = problem.environment.factory
    if engine not in factory.engines:
        pytest.skip(f"{engine} is not installed")
    with (
        CPORMetaEngineImpl[factory.engine(engine)]() as planner,
        patch.object(planner.engine, "solve", wraps=planner.engine.solve) as solve,
    ):
        result: Any = planner.solve(problem)
        assert validate(problem, result.plan).result == "valid"
        assert solve.call_count == int(result.metrics["classical_planner_calls"]) > 0
    with (
        SDRMetaEngineImpl[factory.engine(engine)](problem) as online,
        patch.object(online.engine, "solve", wraps=online.engine.solve) as solve,
    ):
        execute(online, SDRSimulator(problem, 1), MAX_STEPS[name])
        assert solve.call_count == int(online.metrics["classical_planner_calls"]) > 0
