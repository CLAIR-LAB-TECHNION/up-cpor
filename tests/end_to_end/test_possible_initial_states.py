# SPDX-License-Identifier: GPL-3.0-or-later
"""Conformant problems made from a list of possible initial states."""

import random
from collections.abc import Iterator, Sequence
from typing import Any

from unified_planning.engines import PlanGenerationResultStatus as Status

from end_to_end.executions import load
from end_to_end.states_problem import make_contingent_problem_from_possible_initial_states
from end_to_end.viplan_states import VIPLAN_STATES, State
from harness.validator import validate
from up_cpor.engine import CPORImpl


def cases(repetitions: int) -> Iterator[tuple[str, Sequence[State]]]:
    """The representative states, the first one alone, and the true one with random sets of uncertain ones, whose sizes
    are the powers of two."""
    rng = random.Random(0)
    for name, states in VIPLAN_STATES.items():
        yield name, states.representative_states
        yield name, states.representative_states[:1]
        uncertain = states.uncertain_states()
        sizes = [0, *(2**k for k in range(len(uncertain).bit_length()))]
        for size in sizes * repetitions:
            yield name, [states.true_state, *rng.sample(uncertain, size)]


def pytest_generate_tests(metafunc):
    repetitions = 40 if metafunc.config.getoption("--all-problems") else 1
    metafunc.parametrize(("name", "states"), [*cases(repetitions)], ids=lambda v: v if isinstance(v, str) else len(v))


def test_one_plan_works_from_every_state(name, states):
    problem = load(name)
    values = [
        {problem.fluent(fluent)(*map(problem.object, objects)): value for (fluent, *objects), value in state.items()}
        for state in states
    ]
    uncertain = make_contingent_problem_from_possible_initial_states(problem, values)
    result: Any = CPORImpl().solve(uncertain)
    assert result.status == Status.SOLVED_SATISFICING
    assert validate(uncertain, result.plan).result == "valid"
    node = result.plan.root_node
    while node.children:
        [(observation, node)] = node.children
        assert observation == {}
