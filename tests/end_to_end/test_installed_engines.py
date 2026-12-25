# SPDX-License-Identifier: GPL-3.0-or-later
"""The meta-engines over the classical planners that are installed for unified-planning, on benchmark problems."""

from typing import Any

import pytest

from end_to_end.executions import MAX_STEPS, execute, load
from harness.validator import validate
from up_cpor.engine import CPORMetaEngineImpl, SDRMetaEngineImpl
from up_cpor.simulator import SDRSimulator

pytestmark = pytest.mark.engines
QUICK = ["blocks2", "wumpus05"]
PROBLEMS = [*QUICK, "blocks3", "blocks7", "colorballs2-2", "doors5", "doors15", "unix1"]
CASES = [(engine, name) for engine in ("fast-downward", "enhsp", "tamer", "pyperplan") for name in PROBLEMS]
CASES.append(("enhsp", "localize5"))  # it has too many conditional effects for the others


@pytest.mark.parametrize(("engine", "name"), CASES)
def test_benchmark_problem(engine, name, request):
    if name not in QUICK and not request.config.getoption("--all-problems"):
        pytest.skip("takes long")
    problem = load(name)
    factory = problem.environment.factory
    if engine not in factory.engines:
        pytest.skip(f"{engine} is not installed")
    with CPORMetaEngineImpl[factory.engine(engine)]() as planner:
        result: Any = planner.solve(problem)
        assert validate(problem, result.plan).result == "valid"
    with SDRMetaEngineImpl[factory.engine(engine)](problem) as online:
        execute(online, SDRSimulator(problem, 1), MAX_STEPS[name])
