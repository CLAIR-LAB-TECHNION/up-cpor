# SPDX-License-Identifier: GPL-3.0-or-later
"""Benchmark problems, their initial worlds, and executions of the online planner."""

import argparse
from collections.abc import Iterator

from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem, ExecutionEnvironment

from harness.manifest import add_source_arguments, load_manifest, load_problem
from up_cpor import _core
from up_cpor.engine import SDRImpl
from up_cpor.grounding import ground

MAX_STEPS = 1000


def load(name: str) -> ContingentProblem:
    parser = argparse.ArgumentParser()
    add_source_arguments(parser)
    return load_problem(parser.parse_args(load_manifest()[name].source))


def initial_worlds(problem: ContingentProblem) -> Iterator[dict[FNode, bool]]:
    """The values of the hidden fluents in every initial state. There may be at most 256."""
    from oracles import testing  # skips the test on a wheel

    of = ground(problem)
    for world in testing.ExplicitBelief(of.core, 256, _core.Run()).worlds:
        yield {fluent: world.initial[fact] for fluent, fact in of.facts.items() if of.core.is_hidden(fact)}


def execute(planner: SDRImpl, environment: ExecutionEnvironment) -> list[str]:
    """What the planner does until it knows that the goal is reached, which must be true. The environment raises an
    exception if an action is not applicable."""
    actions = []
    while (action := planner.get_action()) is not None:
        actions.append(str(action))
        assert len(actions) <= MAX_STEPS
        planner.update(environment.apply(action))
    assert environment.is_goal_reached()
    return actions
