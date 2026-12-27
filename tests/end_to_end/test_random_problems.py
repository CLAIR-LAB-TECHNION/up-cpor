# SPDX-License-Identifier: GPL-3.0-or-later
"""The engines on random problems that they must solve."""

import random
from typing import Any

import pytest
from unified_planning.environment import Environment
from unified_planning.exceptions import UPUnreachableCodeError
from unified_planning.io import PDDLReader, PDDLWriter
from unified_planning.model.contingent import ContingentProblem

from end_to_end.executions import execute
from end_to_end.random_problems import solvable_problem
from harness.validator import validate
from up_cpor.engine import CPORImpl, SDRImpl
from up_cpor.simulator import SDRSimulator

ONLINE: dict[str, list[Any]] = {"random_seed": [0, 1, 2], "sample_size": [1, 2, 5], "sampler": ["random", "diverse"]}
OFFLINE: dict[str, list[Any]] = {**ONLINE, "reuse": [True, False]}


def pytest_generate_tests(metafunc: pytest.Metafunc) -> None:
    metafunc.parametrize("seed", range(1000 if metafunc.config.getoption("--all-problems") else 40))


def through_pddl(problem: ContingentProblem) -> ContingentProblem:
    """The problem as it is after it was written to PDDL and read from it."""
    writer = PDDLWriter(problem, rewrite_bool_assignments=True)
    try:
        read: Any = PDDLReader(Environment()).parse_problem_string(writer.get_domain(), writer.get_problem())
    except UPUnreachableCodeError:  # a condition is simplified to a constant, which PDDL does not have
        return problem
    return read


def test_a_problem_without_dead_ends_is_solved(seed):
    """Every second one with the default parameters, and the others with random ones. Every fourth one comes from
    PDDL."""
    problem = solvable_problem(seed)
    if seed % 4 == 0:
        problem = through_pddl(problem)
    rng = random.Random(seed)

    def parameters(values: dict[str, list[Any]]) -> dict[str, Any]:
        return {name: rng.choice(choices) for name, choices in values.items()} if seed % 2 else {}

    result: Any = CPORImpl(**parameters(OFFLINE)).solve(problem)
    assert result.plan is not None, result.log_messages
    assert validate(problem, result.plan).result == "valid"
    execute(SDRImpl(problem, **parameters(ONLINE)), SDRSimulator(problem, seed), 1000)
