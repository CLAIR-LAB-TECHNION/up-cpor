# SPDX-License-Identifier: GPL-3.0-or-later
"""The options of the end-to-end tests."""

import pytest

from harness.manifest import load_manifest
from up_cpor import _core
from up_cpor.engine import DEFAULT_COMPONENTS, Components


def pytest_addoption(parser: pytest.Parser) -> None:
    parser.addoption(
        "--all-problems",
        action="store_true",
        help="also run what takes long: the large benchmark problems, more engines and many more random problems",
    )
    parser.addoption(
        "--check-components",
        action="store_true",
        help="compare what the planner asks about possible worlds, and its classical planner, with exact components",
    )


def pytest_generate_tests(metafunc: pytest.Metafunc) -> None:
    if "problem_name" in metafunc.fixturenames:
        run_all = metafunc.config.getoption("--all-problems")
        names = [name for name, problem in load_manifest().items() if problem.small or (run_all and problem.parses)]
        metafunc.parametrize("problem_name", names)


@pytest.fixture
def components(request: pytest.FixtureRequest) -> Components:
    """The replaceable parts of the planners."""
    if not request.config.getoption("--check-components"):
        return DEFAULT_COMPONENTS
    from oracles import testing as exact

    def checked_belief(problem: _core.Problem, run: _core.Run) -> _core.Belief:
        belief = DEFAULT_COMPONENTS.initial_belief(problem, run)
        return exact.CheckedBelief(problem, belief, exact.ExplicitBelief(problem, 256, run))

    search = exact.BfsPlanner(max_states=2000)
    return Components(exact.CheckedPlanner(DEFAULT_COMPONENTS.classical_planner, search), checked_belief)
