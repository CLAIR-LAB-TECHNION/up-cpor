# SPDX-License-Identifier: GPL-3.0-or-later
"""The initial states of a problem built from a list of possible initial states."""

from itertools import product

import pytest
from states_problem import make_contingent_problem_from_possible_initial_states
from unified_planning.exceptions import UPUsageError
from unified_planning.model import Fluent, FNode, InstantaneousAction, Problem
from unified_planning.model.contingent import ContingentProblem
from unified_planning.shortcuts import IntType, UserType


def _problem() -> Problem:
    """Fluents a and b are false by default and c is true by default; initially a is true and c is false."""
    problem = Problem("letters")
    for name in "abc":
        problem.add_fluent(name, default_initial_value=name == "c")
    problem.set_initial_value(problem.fluent("a"), True)
    problem.set_initial_value(problem.fluent("c"), False)
    finish = InstantaneousAction("finish")
    finish.add_precondition(problem.fluent("a"))
    finish.add_effect(problem.fluent("b"), True)
    problem.add_action(finish)
    problem.add_goal(problem.fluent("b"))
    return problem


def _atom(literal: FNode) -> FNode:
    return literal.arg(0) if literal.is_not() else literal


def _number_true(literals: list[FNode], world: dict[FNode, bool]) -> int:
    return sum(world[_atom(literal)] != literal.is_not() for literal in literals)


def _initial_states(problem: ContingentProblem) -> set[str]:
    """The letters that are true in each model of the initial constraints, joined."""
    hidden = sorted({_atom(literal) for literal in problem.hidden_fluents}, key=str)
    states = set()
    for values in product((False, True), repeat=len(hidden)):
        world = dict(zip(hidden, values, strict=True))
        if all(_number_true(clause, world) >= 1 for clause in problem.or_constraints) and all(
            _number_true(group, world) == 1 for group in problem.oneof_constraints
        ):
            letters = [problem.fluent(name)() for name in "abc"]
            true = [x for x in letters if world.get(x, problem.initial_value(x).is_true())]
            states.add("".join(map(str, true)))
    return states


@pytest.mark.parametrize(
    ("states", "expected"),
    [
        ([{"a": True, "b": False}, {"a": False, "b": True}], {"ac", "bc"}),
        ([{"a": True, "b": False}], {"ac"}),
        ([{"a": True, "b": False}, {"a": True, "b": False}], {"ac"}),
        ([{"a": False, "b": False}, {"a": False, "b": True}], {"c", "bc"}),
        ([{"a": True}, {"b": True}], {"ac", "bc", "abc"}),
        ([{"a": True, "c": False}, {"b": False, "c": False}], {"a", "ab", ""}),
        ([{}, {"b": False}], {"c", "bc"}),
        ([{}], {"c"}),
    ],
)
def test_initial_states_are_the_given_ones(states: list[dict[str, bool]], expected: set[str]) -> None:
    problem = _problem()
    assignments = [{problem.fluent(name)(): value for name, value in state.items()} for state in states]
    result = make_contingent_problem_from_possible_initial_states(problem, assignments)
    assert _initial_states(result) == expected


def test_only_the_initial_state_differs() -> None:
    base = ContingentProblem("base")
    problem = _problem()
    problem._clone_to(base)
    a, b = base.fluent("a")(), base.fluent("b")()
    base.add_oneof_initial_constraint([a, b])
    base.add_fluent("initial_state", default_initial_value=False)

    result = make_contingent_problem_from_possible_initial_states(base, [{a: False}, {b: False}])
    assert _initial_states(result) == {"c", "ac", "bc"}
    assert (result.name, result.actions, result.goals) == (base.name, base.actions, base.goals)
    assert set(base.fluents) < set(result.fluents)
    assert len({fluent.name for fluent in result.fluents}) == len(base.fluents) + 2
    assert base.initial_value(a).is_true() and len(base.oneof_constraints) == 1


def test_invalid_states_are_rejected() -> None:
    problem = _problem()
    room = UserType("room")
    lifted = problem.add_fluent("lit", at=room, default_initial_value=False)
    count = problem.add_fluent("count", IntType(), default_initial_value=0)
    enter = InstantaneousAction("enter", room=room)
    not_a = problem.environment.expression_manager.Not(problem.fluent("a"))
    with pytest.raises(UPUsageError, match="At least one"):
        make_contingent_problem_from_possible_initial_states(problem, [])
    for key in (not_a, count(), Fluent("d")(), lifted(enter.parameter("room"))):
        with pytest.raises(UPUsageError, match="not a ground Boolean fluent"):
            make_contingent_problem_from_possible_initial_states(problem, [{key: True}])
