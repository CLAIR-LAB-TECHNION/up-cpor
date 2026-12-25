# SPDX-License-Identifier: GPL-3.0-or-later
"""The initial states of a problem built from a list of possible initial states."""

from itertools import product
from typing import Any

import pytest
from unified_planning.exceptions import UPUsageError
from unified_planning.model import Fluent, FNode, InstantaneousAction, Object, Problem
from unified_planning.model.contingent import ContingentProblem
from unified_planning.shortcuts import IntType, UserType

from end_to_end.states_problem import make_contingent_problem_from_possible_initial_states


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
    known = {atom: value.is_true() for atom, value in problem.initial_values.items()}
    unknown = [fluent() for fluent in problem.fluents if fluent() not in known]
    states = set()
    for values in product((False, True), repeat=len(unknown)):
        world = known | dict(zip(unknown, values, strict=True))
        if all(_number_true(clause, world) >= 1 for clause in problem.or_constraints) and all(
            _number_true(group, world) == 1 for group in problem.oneof_constraints
        ):
            states.add("".join(name for name in "abc" if world[problem.fluent(name)()]))
    return states


@pytest.mark.parametrize(
    ("states", "expected", "added_fluents"),
    [
        ([{"a": True, "b": False}, {"a": False, "b": True}], {"ac", "bc"}, 2),
        ([{"a": True, "b": False}], {"ac"}, 0),
        ([{"a": True, "b": False}, {"a": True, "b": False}], {"ac"}, 0),
        (
            [{"a": a, "b": b} for a, b in ((False, False), (True, False), (True, False), (False, True))],
            {"c", "ac", "bc"},
            3,
        ),
        ([{"a": False, "b": False}, {"a": False, "b": True}], {"c", "bc"}, 2),
        ([{"a": True}, {"b": True}], {"ac", "bc", "abc"}, 2),
        ([{"a": True, "c": False}, {"b": False, "c": False}], {"a", "ab", ""}, 2),
        ([{}, {"b": False}], {"c", "bc"}, 2),
        ([{}], {"c"}, 0),
    ],
)
def test_initial_states_are_the_given_ones(
    states: list[dict[str, bool]], expected: set[str], added_fluents: int
) -> None:
    problem = _problem()
    assignments = [{problem.fluent(name)(): value for name, value in state.items()} for state in states]
    result = make_contingent_problem_from_possible_initial_states(problem, assignments)
    assert _initial_states(result) == expected
    assert len(result.fluents) == len(problem.fluents) + added_fluents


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
    assert base.explicit_initial_values == problem.explicit_initial_values
    assert base.oneof_constraints == [[a, b]] and not base.or_constraints


def test_invalid_states_are_rejected() -> None:
    problem = _problem()
    a = problem.fluent("a")()
    room = UserType("room")
    problem.add_object("kitchen", room)
    lifted = problem.add_fluent("lit", at=room, default_initial_value=False)
    count = problem.add_fluent("count", IntType(), default_initial_value=0)
    enter = InstantaneousAction("enter", room=room)
    em = problem.environment.expression_manager
    with pytest.raises(UPUsageError, match="At least one"):
        make_contingent_problem_from_possible_initial_states(problem, [])
    for key in (em.Not(a), count(), Fluent("d")(), lifted(enter.parameter("room")), lifted(Object("cellar", room))):
        with pytest.raises(UPUsageError, match="not a ground Boolean fluent"):
            make_contingent_problem_from_possible_initial_states(problem, [{key: True}])
    constant: Any = em.FALSE()
    with pytest.raises(UPUsageError, match="not a bool"):
        make_contingent_problem_from_possible_initial_states(problem, [{a: constant}])
