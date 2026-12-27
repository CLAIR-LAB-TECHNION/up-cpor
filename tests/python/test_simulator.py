# SPDX-License-Identifier: GPL-3.0-or-later
"""The simulated environment."""

import pytest
from unified_planning.exceptions import UPUnsupportedProblemTypeError, UPUsageError
from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.plans import ActionInstance
from unified_planning.shortcuts import FALSE, TRUE, Fluent, InstantaneousAction, Not, Object, UserType

from up_cpor import simulator as simulation
from up_cpor.simulator import SDRSimulator

DIRECTORY = UserType("directory")
A, B = Object("a", DIRECTORY), Object("b", DIRECTORY)
IN, AT, ABOVE = Fluent("in", x=DIRECTORY), Fluent("at", x=DIRECTORY), Fluent("above", x=DIRECTORY, y=DIRECTORY)


def search() -> ContingentProblem:
    """A file is in one of two directories. It can be taken from the present directory if it is there, and put back."""
    problem = ContingentProblem("search")
    problem.add_objects([A, B])
    for fluent in (IN, AT, ABOVE):
        problem.add_fluent(fluent, default_initial_value=False)
    problem.set_initial_value(ABOVE(A, B), True)
    problem.add_oneof_initial_constraint([IN(A), IN(B)])
    enter = InstantaneousAction("enter", x=DIRECTORY)
    enter.add_effect(AT(enter.x), True)
    ls = SensingAction("ls", x=DIRECTORY)
    ls.add_precondition(AT(ls.x))
    ls.add_observed_fluent(Not(IN(ls.x)))
    look = SensingAction("look", x=DIRECTORY, y=DIRECTORY)  # what it observes is known and never changes
    look.add_observed_fluent(Not(ABOVE(look.y, look.x)))
    take = InstantaneousAction("take", x=DIRECTORY)
    take.add_precondition(IN(take.x))
    take.add_precondition(AT(take.x))
    take.add_effect(IN(take.x), False)
    put = InstantaneousAction("put", x=DIRECTORY)
    put.add_effect(IN(put.x), True)
    problem.add_actions([enter, ls, look, take, put])
    problem.add_goal(Not(IN(A)))
    problem.add_goal(Not(IN(B)))
    return problem


@pytest.mark.parametrize(("place", "other"), [(A, B), (B, A)])
def test_an_execution(place, other):
    """Observations speak of the fluent, also if an action observes the negation, and of its present value."""
    problem = search()
    simulator = SDRSimulator(problem, world={IN(A): place == A})

    def reported(action, *parameters):
        return simulator.apply(ActionInstance(problem.action(action), parameters))

    known = {ABOVE(A, A): False, ABOVE(A, B): True, ABOVE(B, A): False, ABOVE(B, B): False}
    assert simulator.state == {IN(place): True, IN(other): False, AT(A): False, AT(B): False, **known}
    assert reported("look", A, B) == {ABOVE(B, A): FALSE()}
    assert reported("look", B, A) == {ABOVE(A, B): TRUE()}
    for x, value in ((other, FALSE()), (place, TRUE())):
        assert reported("enter", x) == {}
        assert reported("ls", x) == {IN(x): value}
    assert simulator.is_goal_reached() is False
    assert reported("take", place) == {}
    assert reported("ls", place) == {IN(place): FALSE()}
    assert simulator.is_goal_reached() is True
    assert simulator.state == {IN(A): False, IN(B): False, AT(A): True, AT(B): True, **known}
    assert reported("put", other) == {}
    assert simulator.is_goal_reached() is False


def test_an_inapplicable_action_is_refused_and_changes_nothing():
    """That is also an action that only has the name of one of the simulated problem."""
    problem = search()
    simulator = SDRSimulator(problem)
    before = simulator.state
    take, enter, ls = problem.action("take"), problem.action("enter"), problem.action("ls")
    assert isinstance(enter, InstantaneousAction)
    enter.add_precondition(Not(ABOVE(B, A)))
    for action in (take, enter, ls):
        with pytest.raises(UPUsageError, match="not an applicable action"):
            simulator.apply(ActionInstance(action, [A]))
    assert simulator.state == before


def test_the_actions_of_an_equal_problem_are_executed():
    simulator = SDRSimulator(search())
    simulator.apply(ActionInstance(search().action("enter"), [A]))
    assert simulator.state[AT(A)] is True


def test_an_action_whose_report_failed_is_not_executed(monkeypatch):
    def fail(*_):
        raise MemoryError

    problem = search()
    simulator = SDRSimulator(problem)
    before = simulator.state
    monkeypatch.setattr(simulation, "observation", fail)
    with pytest.raises(MemoryError):
        simulator.apply(ActionInstance(problem.action("enter"), [A]))
    assert simulator.state == before


def hidden_state(simulator: SDRSimulator) -> tuple[bool, ...]:
    return simulator.state[IN(A)], simulator.state[IN(B)]


def test_the_seed_selects_one_of_the_possible_states():
    states = [hidden_state(SDRSimulator(search(), seed)) for seed in range(20)]
    assert set(states) == {(True, False), (False, True)}
    assert states == [hidden_state(SDRSimulator(search(), seed)) for seed in range(20)]
    assert states[0] == hidden_state(SDRSimulator(search()))


def test_the_seed_selects_what_the_given_world_leaves_open():
    problem = search()
    problem.add_unknown_initial_constraint(ABOVE(B, A))
    states = [SDRSimulator(problem, seed, {IN(B): True}).state for seed in range(20)]
    assert {(state[IN(A)], state[IN(B)], state[ABOVE(B, A)]) for state in states} == {
        (False, True, False),
        (False, True, True),
    }


@pytest.mark.parametrize("world", [{IN(A): True, IN(B): True}, {IN(A): False, IN(B): False}], ids=str)
def test_worlds_that_the_problem_excludes(world):
    with pytest.raises(UPUsageError, match="no initial state with the given values"):
        SDRSimulator(search(), world=world)


@pytest.mark.parametrize(
    "world", [{AT(A): False}, {ABOVE(A, B): True}, {Not(IN(A)): True}, {IN(A): True, AT(A): False}], ids=str
)
def test_values_that_cannot_be_chosen(world):
    with pytest.raises(UPUsageError, match=r"does not leave the initial value of .* open"):
        SDRSimulator(search(), world=world)


@pytest.mark.parametrize("wrong", [{"random_seed": -1}, {"world": {IN(A): TRUE()}}, {"world": {IN(A): None}}], ids=str)
def test_invalid_arguments(wrong):
    with pytest.raises(UPUsageError, match="must be"):
        SDRSimulator(search(), **wrong)


def test_problems_that_cannot_be_simulated():
    contradictory = search()
    contradictory.add_or_initial_constraint([Not(IN(A))])
    contradictory.add_or_initial_constraint([Not(IN(B))])
    for nothing in (None, dict[FNode, bool]()):
        with pytest.raises(UPUsageError, match=r"no initial state$"):
            SDRSimulator(contradictory, world=nothing)
    unsupported = search()
    unsupported.add_action(SensingAction("no-observation"))
    with pytest.raises(UPUnsupportedProblemTypeError, match="observes 0 fluents"):
        SDRSimulator(unsupported)


def test_a_problem_with_very_many_initial_states():
    problem = ContingentProblem("many")
    things = [Object(f"o{i}", DIRECTORY) for i in range(300)]
    problem.add_objects(things)
    problem.add_fluent(IN, default_initial_value=False)
    for first in range(0, 300, 10):
        problem.add_oneof_initial_constraint([IN(thing) for thing in things[first : first + 10]])
    state = SDRSimulator(problem, 1).state
    for first in range(0, 300, 10):
        assert sum(state[IN(thing)] for thing in things[first : first + 10]) == 1
