# SPDX-License-Identifier: GPL-3.0-or-later
"""Benchmark problems, their initial worlds, and executions of the online planner."""

import argparse
from collections import defaultdict
from collections.abc import Iterator

from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem, ExecutionEnvironment

from harness.manifest import add_source_arguments, load_manifest, load_problem
from up_cpor import _core
from up_cpor.engine import SDRImpl
from up_cpor.grounding import ground

MAX_STEPS = defaultdict(
    lambda: 120, {"doors11": 300, "doors13": 300, "doors15": 500, "wumpus10": 300, "dispose5-3": 1000}
)
"""How many actions the online planner may need, by the name of the problem."""


def load(name: str) -> ContingentProblem:
    parser = argparse.ArgumentParser()
    add_source_arguments(parser)
    return load_problem(parser.parse_args(load_manifest()[name].source))


def initial_worlds(problem: ContingentProblem) -> Iterator[dict[FNode, bool]]:
    """The values of the hidden fluents in every initial state. There may be at most 256."""
    of = ground(problem)
    for world in _worlds(of.core):
        yield {fluent: world.initial[fact] for fluent, fact in of.facts.items() if of.core.is_hidden(fact)}


def _worlds(core: _core.Problem) -> list[_core.World]:
    if hasattr(_core, "testing"):
        return _core.testing.ExplicitBelief(core, 256, _core.Run()).worlds
    belief = _core.RegressionBelief(core, _core.Run())  # on a wheel, which has no exact belief
    worlds: list[_core.World] = []
    while (world := belief.world([], [world.initial for world in worlds])) is not None:
        worlds.append(world)
        assert len(worlds) <= 256
    return worlds


def execute(planner: SDRImpl, environment: ExecutionEnvironment, max_steps: int) -> list[str]:
    """What the planner does until it knows that the goal is reached, which must be true after at most `max_steps`
    actions. The environment raises an exception if an action is not applicable."""
    actions = []
    while (action := planner.get_action()) is not None:
        actions.append(str(action))
        assert len(actions) <= max_steps
        planner.update(environment.apply(action))
    assert environment.is_goal_reached()
    return actions
