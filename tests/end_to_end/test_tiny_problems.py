# SPDX-License-Identifier: GPL-3.0-or-later
"""The package on tiny problems, compared with everything that can happen in them according to unified-planning."""

import random
from typing import Any

import pytest

from end_to_end.belief_space import BeliefSpace, Execution
from end_to_end.executions import execute
from end_to_end.random_problems import tiny_problem
from harness.validator import validate
from up_cpor import _core
from up_cpor.engine import CPORImpl, SDRImpl
from up_cpor.grounding import ground


def pytest_generate_tests(metafunc: pytest.Metafunc) -> None:
    metafunc.parametrize("seed", range(200 if metafunc.config.getoption("--all-problems") else 20))


def assert_grounded_alike(problem, space):
    """The ground problem has the same initial states and, in every state, the same actions with the same outcomes."""
    of = ground(problem, keep_known_observations=True)
    core, run = of.core, _core.Run()

    def values(state):
        return tuple(state.get_value(fluent).is_true() for fluent in of.fluents)

    worlds = _core.RandomSampler(core).sample(_core.RegressionBelief(core, run), 1000, run)
    assert sorted(tuple(world.initial) for world in worlds) == sorted(map(values, space.initial))
    for state, outcomes in space.outcomes.items():
        before = _core.State(values(state))
        assert core.holds(core.goal, before) == space.is_goal(state)
        assert {
            action.name: (
                tuple(core.progress(number, before)),
                [] if action.observed is None else [of.fluents[action.observed]],
            )
            for number, action in enumerate(core.actions)
            if core.holds(action.precondition, before)
        } == {name: (values(after), [*observation]) for name, (after, observation) in outcomes.items()}


@pytest.mark.filterwarnings("ignore:We cannot establish", "ignore:The Grounder used")
def test_what_has_a_solution_and_no_dead_ends_is_solved(seed):
    """The seed gives problems until there is one that has a solution and no dead ends and needs observations."""
    rng = random.Random(seed)
    while True:
        problem = tiny_problem(rng)
        space = BeliefSpace(problem, 1000)
        assert_grounded_alike(problem, space)
        if space.is_complete and space.needs_observations() and not space.has_dead_ends():
            break
    result: Any = CPORImpl(sample_size=1).solve(problem)
    assert result.plan is not None, result.log_messages
    assert validate(problem, result.plan).result == "valid"
    for state in space.initial:
        execute(SDRImpl(problem, sample_size=1), Execution(space, state), 100)
