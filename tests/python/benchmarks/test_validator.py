# SPDX-License-Identifier: GPL-3.0-or-later
import itertools
import json
import random
import sys
from collections.abc import Iterable, Iterator, Mapping
from pathlib import Path

import pytest
import z3
from unified_planning.model import DurativeAction, Event, FNode, InstantaneousAction, SimulatedEffect, Variable
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode
from unified_planning.shortcuts import (
    FALSE,
    TRUE,
    Always,
    And,
    BoolType,
    Equals,
    Exists,
    Fluent,
    Forall,
    GlobalEndTiming,
    GlobalStartTiming,
    Iff,
    Implies,
    IntType,
    Not,
    Object,
    ObjectExp,
    Or,
    UserType,
)

from harness.plan_graph import Edge, PlanGraph, PlanNode
from harness.validator import main, validate

ROOM = UserType("Room")
OPEN = Fluent("open", BoolType(), room=ROOM)
INSIDE = Fluent("inside")
R1, R2 = Object("r1", ROOM), Object("r2", ROOM)


def rooms() -> ContingentProblem:
    """One of two rooms is open. The agent can look which one, and enter it from outside."""
    problem = ContingentProblem("rooms")
    problem.add_objects([R1, R2, Object("chair", UserType("Chair"))])
    problem.add_fluent(OPEN, default_initial_value=False)
    problem.add_fluent(INSIDE, default_initial_value=False)
    problem.add_oneof_initial_constraint([OPEN(R1), OPEN(R2)])
    look = SensingAction("look", room=ROOM)
    look.add_observed_fluent(OPEN(look.parameter("room")))
    look_shut = SensingAction("look-shut", room=ROOM)
    look_shut.add_observed_fluent(Not(OPEN(look_shut.parameter("room"))))
    look_shut.add_precondition(Not(INSIDE))
    look_around = SensingAction("look-around")
    look_around.add_observed_fluents([OPEN(R1), OPEN(R2)])
    enter = InstantaneousAction("enter", room=ROOM)
    enter.add_precondition(OPEN(enter.parameter("room")))
    enter.add_precondition(Not(INSIDE))
    enter.add_effect(INSIDE, True)
    leave = InstantaneousAction("leave")
    leave.add_effect(INSIDE, False)
    problem.add_actions([look, look_shut, look_around, enter, leave])
    problem.add_goal(INSIDE)
    return problem


def flat(*fluents: str, goal: FNode | None = None) -> tuple[ContingentProblem, list[FNode]]:
    """A problem with fluents without parameters, false by default, and the action `wait`."""
    problem = ContingentProblem("flat")
    atoms = [problem.add_fluent(name, default_initial_value=False)() for name in fluents]
    problem.add_action(InstantaneousAction("wait"))
    if goal is not None:
        problem.add_goal(goal)
    return problem, atoms


Node = tuple[str, list[tuple[Mapping[str, bool | str], int]]]


def graph(*nodes: Node) -> PlanGraph:
    """Nodes from an action call such as "look r1" and children keyed by atoms such as "open r1"."""
    return PlanGraph(
        [
            PlanNode(
                call.split()[0],
                tuple(call.split()[1:]),
                [Edge(tuple((tuple(atom.split()), v) for atom, v in seen.items()), target) for seen, target in edges],
            )
            for call, edges in nodes
        ]
    )


def chain(*calls: str) -> PlanGraph:
    nodes: list[Node] = [(call, [({}, i + 1)]) for i, call in enumerate(calls[:-1])]
    return graph(*nodes, (calls[-1], []))


YES, NO = {"open r1": True}, {"open r1": False}
ENTER_BOTH: list[Node] = [("enter r1", []), ("enter r2", [])]
ENTER_AND: list[Node] = [("look r1", [(YES, 1), (NO, 2)]), ("enter r1", [({}, 3)]), ("enter r2", [])]
"""Node 3 comes after entering r1."""


@pytest.mark.parametrize(
    ("sensing", "other"), [("look r1", {}), ("look-shut r1", {}), ("look-around", {"open r2": False})]
)
def test_branching_plan_is_valid(sensing: str, other: dict[str, bool]) -> None:
    opposite = {atom: not value for atom, value in other.items()}
    assert validate(rooms(), graph((sensing, [(YES | other, 1), (NO | opposite, 2)]), *ENTER_BOTH)).result == "valid"


@pytest.mark.parametrize(
    ("plan", "reason"),
    [
        (chain("fly r1"), "unknown action"),
        (chain("enter"), "1 parameters expected"),
        (chain("enter chair"), "chair is not an object of type Room"),
        (chain("enter r3"), "r3 is not an object"),
        (graph(("leave", [(YES, 1), (NO, 2)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (graph(("leave", [({}, 1), ({}, 2)]), *ENTER_BOTH), "two children for the same outcome"),
        (graph(("look r1", [({}, 1)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (graph(("look r1", [(YES, 1), ({}, 2)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (graph(("look r2", [(YES, 1), (NO, 2)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (graph(("look-around", [(YES, 1), (NO, 2)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (graph(("look r1", [(YES | {"open r2": False}, 1)]), *ENTER_BOTH), "not keyed by what the action observes"),
        (
            PlanGraph([PlanNode("look", ("r1",), [Edge((((("open", "r1"), "lit"), (("open", "r1"), True))), 0)])]),
            "not keyed",
        ),
        (graph(("look r1", [(YES, 1), (NO, 2), (NO, 1)]), *ENTER_BOTH), "two children for the same outcome"),
        (graph(("look r1", [(YES, 1), (NO, 2), (YES, 2)]), *ENTER_BOTH), "two children for the same outcome"),
        (graph(("look r1", [(YES, 1), ({"open r1": "lit"}, 2)]), *ENTER_BOTH), "a value that is not a Boolean"),
        (graph(("look-around", [(YES | {"open r2": "lit"}, 1)]), *ENTER_BOTH), "a value that is not a Boolean"),
        (graph(("look r1", [(YES, 1), (NO, 3)]), *ENTER_BOTH), "a child is not a node of the plan"),
        (graph(("look r1", [(YES, 1), (NO, -1)]), *ENTER_BOTH), "a child is not a node of the plan"),
        (graph(("leave", [({}, 1)]), ("leave", [({}, 0)])), "node 0, leave() is on a cycle"),
        (graph(("leave", [({}, 1)]), ("enter r1", [({}, 1)])), "node 1, enter(r1) is on a cycle"),
    ],
)
def test_malformed_plan(plan: PlanGraph, reason: str) -> None:
    verdict = validate(rooms(), plan)
    assert verdict.result == "invalid"
    assert verdict.reason.startswith("malformed")
    assert reason in verdict.reason


@pytest.mark.parametrize(
    ("plan", "reason", "witness"),
    [
        (chain("enter r1", "leave"), "at node 0, enter(r1), the precondition open(room) can be", ("open r2",)),
        (graph(("look r1", [(YES, 2), (NO, 1)]), *ENTER_BOTH), "the precondition open(room) can be false", None),
        (graph(*ENTER_AND, ("enter r1", [])), "at node 3, enter(r1), the precondition (not inside)", ("open r1",)),
        (graph(*ENTER_AND, ("look-shut r1", [])), "at node 3, look-shut(r1), the precondition", ("open r1",)),
        (graph(("look r1", [(YES, 1)]), *ENTER_BOTH), "the plan ends after node 0, look(r1)", ("open r2",)),
        (graph(("look r1", [(YES, 1), (NO, 2)]), ENTER_BOTH[0], ("leave", [])), "ends after node 2", ("open r2",)),
        (PlanGraph([]), "the plan is empty and the goal inside can be false", None),
    ],
)
def test_plan_that_fails_in_a_world(plan: PlanGraph, reason: str, witness: tuple[str, ...] | None) -> None:
    verdict = validate(rooms(), plan)
    assert verdict.result == "invalid"
    assert reason in verdict.reason
    assert verdict.witness is not None
    assert witness in (None, verdict.witness)


def test_empty_plan_is_valid_if_the_goal_holds_initially() -> None:
    problem = rooms()
    problem.set_initial_value(INSIDE, True)
    assert validate(problem, PlanGraph([])).result == "valid"
    problem.add_goal(OPEN(R1))
    assert validate(problem, PlanGraph([])).witness == ("open r2",)


def test_child_that_no_world_reaches_is_not_executed() -> None:
    plan = graph(("look r1", [(YES, 1), (NO, 2)]), ("look r1", [(YES, 3), (NO, 3)]), ENTER_BOTH[1], ENTER_BOTH[0])
    assert validate(rooms(), plan).result == "valid"


def test_unified_planning_plan_with_a_shared_node() -> None:
    """Two branches that differ in the state meet again. Unfolded, the plan has 2^60 branches."""
    problem = rooms()
    lit = problem.add_fluent("lit", default_initial_value=False)
    toggle = InstantaneousAction("switch-on")
    toggle.add_effect(lit, True)
    problem.add_action(toggle)

    def node(name: str, *objects: Object) -> ContingentPlanNode:
        return ContingentPlanNode(ActionInstance(problem.action(name), tuple(ObjectExp(o) for o in objects)))

    def look(if_open: ContingentPlanNode, if_shut: ContingentPlanNode) -> ContingentPlanNode:
        sensing = node("look", R1)
        sensing.add_child({OPEN(R1): TRUE()}, if_open)
        sensing.add_child({OPEN(R1): FALSE()}, if_shut)
        return sensing

    root = look(node("enter", R1), node("enter", R2))
    for _ in range(60):
        detour = node("switch-on")
        detour.add_child({}, root)
        root = look(root, detour)
    assert validate(problem, ContingentPlan(root)).result == "valid"
    problem.add_goal(lit)
    verdict = validate(problem, ContingentPlan(root))
    assert (verdict.result, verdict.witness) == ("invalid", ("open r1",))


def test_branches_that_changed_different_atoms_meet() -> None:
    """Each of the four outcomes of `look` has an action that changes an atom of its own."""
    problem, (x, y, *atoms) = flat("x", "y", "a", "b", "c", "d")
    problem.set_initial_value(atoms[-1], True)
    for atom in (x, y):
        problem.add_unknown_initial_constraint(atom)
    look = SensingAction("look")
    look.add_observed_fluents([x, y])
    problem.add_action(look)
    outcomes = list(itertools.product([True, False], repeat=2))
    for atom, (seen_x, seen_y) in zip(atoms, outcomes, strict=True):
        change = InstantaneousAction(f"change-{atom}")
        change.add_effect(atom, atom is not atoms[-1])
        problem.add_action(change)
        problem.add_goal(Iff(Iff(atom, atom is not atoms[-1]), And(Iff(x, seen_x), Iff(y, seen_y))))

    def plan(*changed: str) -> PlanGraph:
        changes: list[Node] = [(f"change-{name}", [({}, 5)]) for name in changed]
        return graph(("look", [({"x": a, "y": b}, i) for i, (a, b) in enumerate(outcomes, 1)]), *changes, ("wait", []))

    assert validate(problem, plan("a", "b", "c", "d")).result == "valid"
    assert validate(problem, plan("b", "a", "c", "d")).witness in [("x", "y"), ("x",)]
    assert validate(problem, plan("a", "b", "d", "c")).witness in [("y",), ()]


def test_long_plan_whose_formulas_grow_with_every_step() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_unknown_initial_constraint(p)
    problem.add_unknown_initial_constraint(q)
    swap = InstantaneousAction("swap")
    swap.add_effect(p, True, And(q, Not(p)))
    swap.add_effect(p, False, And(p, Not(q)))
    swap.add_effect(q, True, And(p, Not(q)))
    swap.add_effect(q, False, And(q, Not(p)))
    problem.add_action(swap)
    problem.add_goal(Or(p, Not(p)))
    assert validate(problem, chain(*["swap"] * 2000)).result == "valid"


def worlds(problem: ContingentProblem, atoms: Iterable[FNode]) -> set[frozenset[str]]:
    """The initial worlds, as the sets of `atoms` that are true, found by asking for each world whether it is one."""
    atoms = list(atoms)
    found = set()
    for values in itertools.product([True, False], repeat=len(atoms)):
        excluding = problem.clone()
        excluding.clear_goals()
        excluding.add_goal(Or(Not(atom) if value else atom for atom, value in zip(atoms, values, strict=True)))
        if validate(excluding, chain("wait")).result == "invalid":
            found.add(frozenset(str(atom) for atom, value in zip(atoms, values, strict=True) if value))
    return found


def test_oneof_is_exactly_one_of_its_members_whatever_their_explicit_values() -> None:
    problem, (p, q, r) = flat("p", "q", "r")
    problem.set_initial_value(p, True)
    problem.set_initial_value(r, True)
    problem.add_oneof_initial_constraint([p, Not(q)])
    assert worlds(problem, [p, q, r]) == {frozenset({"p", "q", "r"}), frozenset({"r"})}


def test_oneof_counts_a_member_as_often_as_it_occurs() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_oneof_initial_constraint([p, p, q])
    assert worlds(problem, [p, q]) == {frozenset({"q"})}


def test_constraint_members_can_be_conjunctions() -> None:
    problem, (p, q, r) = flat("p", "q", "r")
    problem.add_oneof_initial_constraint([And(p, q, r), Not(p)])
    without_p = {frozenset({"q", "r"}), frozenset({"q"}), frozenset({"r"}), frozenset()}
    assert worlds(problem, [p, q, r]) == {frozenset({"p", "q", "r"})} | without_p


def test_constraint_members_can_be_quantified() -> None:
    problem, _ = flat()
    problem.add_objects([R1, R2])
    problem.add_fluent(OPEN, default_initial_value=False)
    room = Variable("room", ROOM)
    problem.add_oneof_initial_constraint([Forall(OPEN(room), room), Not(OPEN(R1))])
    both = frozenset({"open(r1)", "open(r2)"})
    assert worlds(problem, [OPEN(R1), OPEN(R2)]) == {both, frozenset({"open(r2)"}), frozenset()}
    problem.add_or_initial_constraint([Exists(OPEN(room), room)])
    assert worlds(problem, [OPEN(R1), OPEN(R2)]) == {both, frozenset({"open(r2)"})}


def test_atom_that_occurs_only_negated_is_hidden() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_or_initial_constraint([Not(p), Not(q)])
    assert worlds(problem, [p, q]) == {frozenset(), frozenset({"p"}), frozenset({"q"})}


def test_atom_without_a_value_is_inconclusive() -> None:
    problem, _ = flat()
    problem.add_fluent("p")
    assert "p has no initial value" in validate(problem, chain("wait")).reason
    problem.add_unknown_initial_constraint(problem.fluent("p"))
    assert validate(problem, chain("wait")).result == "valid"


def test_number_without_a_value_does_not_matter() -> None:
    problem, _ = flat()
    problem.add_fluent("level", IntType())
    assert validate(problem, chain("wait")).result == "valid"


def test_contradictory_constraints_are_inconclusive() -> None:
    problem, (p,) = flat("p")
    problem.add_or_initial_constraint([p])
    problem.add_or_initial_constraint([Not(p)])
    verdict = validate(problem, chain("wait"))
    assert (verdict.result, verdict.reason) == ("inconclusive", "no initial state satisfies the initial constraints")


def test_action_that_adds_and_deletes_an_atom_adds_it() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_unknown_initial_constraint(q)
    action = InstantaneousAction("both")
    action.add_effect(p, True, q)
    action.add_effect(p, False)
    problem.add_action(action)
    problem.add_goal(Iff(p, q))
    assert validate(problem, chain("both")).result == "valid"


def test_effect_conditions_read_the_state_before_the_action() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_unknown_initial_constraint(p)
    action = InstantaneousAction("move")
    action.add_effect(p, False)
    action.add_effect(q, True, p)
    problem.add_action(action)
    problem.add_goal(And(Not(p), Implies(q, q)))
    assert validate(problem, chain("move")).result == "valid"
    problem.add_goal(q)
    assert validate(problem, chain("move")).witness == ()


def test_an_effect_assigns_the_value_of_an_expression() -> None:
    problem, (p, q) = flat("p", "q")
    problem.add_unknown_initial_constraint(p)
    problem.add_unknown_initial_constraint(q)
    action = InstantaneousAction("swap")
    action.add_effect(p, q)
    action.add_effect(q, p)
    problem.add_action(action)
    problem.add_goal(Or(p, q))
    assert validate(problem, chain("swap")).witness == ()
    problem.add_or_initial_constraint([And(p, Not(q))])
    problem.add_goal(And(q, Not(p)))
    assert validate(problem, chain("swap")).result == "valid"


def test_an_effect_on_all_objects_assigns_each_its_own_value() -> None:
    problem = rooms()
    room = Variable("room", ROOM)
    action = InstantaneousAction("change-all")
    action.add_effect(OPEN(room), Not(OPEN(room)), forall=[room])
    problem.add_action(action)
    problem.clear_goals()
    problem.add_goal(And(OPEN(R2), Not(OPEN(R1))))
    assert validate(problem, chain("change-all")).witness == ("open r2",)
    problem.add_or_initial_constraint([OPEN(R1)])
    assert validate(problem, chain("change-all")).result == "valid"


def test_quantifiers_and_equality_range_over_the_objects_of_a_type() -> None:
    problem = rooms()
    room, other = Variable("room", ROOM), Variable("other", ROOM)
    action = InstantaneousAction("open-the-others", kept=ROOM)
    kept = action.parameter("kept")
    action.add_precondition(Exists(OPEN(room), room))
    action.add_precondition(Not(Forall(OPEN(room), room)))
    action.add_effect(OPEN(room), True, Not(Equals(room, kept)), forall=[room])
    problem.add_action(action)
    problem.clear_goals()
    problem.add_goal(OPEN(R2))
    assert validate(problem, chain("open-the-others r1")).result == "valid"
    problem.add_goal(Forall(Or(Equals(room, other), OPEN(room)), room, other))
    assert validate(problem, chain("open-the-others r1")).witness == ("open r2",)


PLACE = UserType("Place")
CELLAR, HALL = UserType("Cellar", PLACE), UserType("Hall", PLACE)
LIT = Fluent("lit", BoolType(), place=PLACE)
CELLAR_1, HALL_1, HALL_2, ANY = (
    Variable(name, type_) for name, type_ in (("c", CELLAR), ("h1", HALL), ("h2", HALL), ("p", PLACE))
)


@pytest.mark.parametrize(
    ("goal", "holds"),
    [
        (Exists(LIT(ANY), ANY), True),  # the place is a hall
        (Forall(LIT(HALL_1), HALL_1), False),
        (Exists(And(LIT(HALL_1), LIT(HALL_2)), HALL_1, HALL_2), True),  # both can be the same
        (Forall(Exists(LIT(HALL_1), HALL_1), HALL_1), True),
        (Forall(LIT(CELLAR_1), CELLAR_1), True),  # there is none
        (Exists(LIT(CELLAR_1), CELLAR_1), False),
    ],
    ids=str,
)
def test_quantified_goal(goal: FNode, holds: bool) -> None:
    problem, _ = flat(goal=goal)
    problem.add_objects([Object("bright", HALL), Object("dark", HALL)])
    problem.add_fluent(LIT, default_initial_value=False)
    problem.set_initial_value(LIT(problem.object("bright")), True)
    assert validate(problem, chain("wait")).result == ("valid" if holds else "invalid")


def test_every_problem_has_objects_of_its_own() -> None:
    for number, result in ((1, "valid"), (2, "invalid")):
        problem, _ = flat(goal=Forall(LIT(HALL_1), HALL_1))
        problem.add_objects(Object(f"hall{i}", HALL) for i in range(number))
        problem.add_fluent(LIT, default_initial_value=False)
        problem.set_initial_value(LIT(problem.object("hall0")), True)
        assert validate(problem, chain("wait")).result == result


def test_order_of_arguments() -> None:
    problem, _ = flat()
    problem.add_objects([R1, R2])
    linked = problem.add_fluent("linked", start=ROOM, end=ROOM, default_initial_value=False)
    move = InstantaneousAction("move", start=ROOM, end=ROOM)
    move.add_precondition(linked(*move.parameters))
    problem.add_action(move)
    problem.add_oneof_initial_constraint([linked(R1, R2), linked(R1, R1), linked(R2, R1)])
    verdict = validate(problem, chain("move r1 r2"))
    assert verdict.reason == "at node 0, move(r1, r2), the precondition linked(start, end) can be false"
    assert verdict.witness in [("linked r1 r1",), ("linked r2 r1",)]
    problem.add_or_initial_constraint([linked(R1, R2)])
    assert validate(problem, chain("move r1 r2")).result == "valid"


def test_variables_of_different_types_can_have_the_same_name() -> None:
    problem = rooms()
    free = problem.add_fluent("free", chair=UserType("Chair"), default_initial_value=True)
    room, chair = Variable("x", ROOM), Variable("x", UserType("Chair"))
    problem.clear_goals()
    problem.add_goal(Exists(And(OPEN(room), free(chair)), room, chair))
    assert validate(problem, PlanGraph([])).result == "valid"


def unsupported_problems() -> Iterator[tuple[ContingentProblem, str, str]]:
    problem, _ = flat()
    other = problem.add_fluent("other", default_initial_value=False)
    problem.set_initial_value(problem.add_fluent("opposite", default_initial_value=False), Not(other))
    yield problem, "wait", "the initial value of opposite is (not other)"

    problem, _ = flat()
    level = problem.add_fluent("level", IntType(), default_initial_value=0)
    count = InstantaneousAction("count")
    count.add_increase_effect(level, 1)
    problem.add_action(count)
    yield problem, "count", "the effect"

    problem, _ = flat()
    level = problem.add_fluent("level", IntType(), default_initial_value=0)
    problem.add_goal(Equals(level, 0))
    yield problem, "wait", "the term level is not supported"

    problem, _ = flat()
    level = problem.add_fluent("level", IntType(), default_initial_value=0)
    problem.add_goal(level() < 1)
    yield problem, "wait", "the expression (level < 1) is not supported"

    problem, _ = flat()
    level = problem.add_fluent("level", IntType(), default_initial_value=0)
    copy = InstantaneousAction("copy")
    copy.add_effect(level, level)
    problem.add_action(copy)
    yield problem, "copy", "the expression level is not supported"

    problem, _ = flat()
    problem.add_action(DurativeAction("last"))
    yield problem, "wait", "last is not an instantaneous action"

    problem, (p, q) = flat("p", "q")
    simulated = InstantaneousAction("simulate")
    simulated.add_effect(q, True)
    simulated.set_simulated_effect(SimulatedEffect([p], lambda *_: [TRUE()]))
    problem.add_action(simulated)
    yield problem, "simulate", "simulate is not an instantaneous action with explicit effects"

    problem, (p,) = flat("p")
    problem.add_trajectory_constraint(Always(p))
    yield problem, "wait", "trajectory constraints"

    problem, (p,) = flat("p")
    problem.add_timed_goal(GlobalEndTiming(), p)
    yield problem, "wait", "timed goals"

    problem, (p,) = flat("p")
    problem.add_timed_effect(GlobalStartTiming(5), p, True)
    yield problem, "wait", "timed effects"

    problem, (p,) = flat("p")
    problem.add_event(Event("happen"))
    yield problem, "wait", "events"

    problem, (p, q) = flat("p", "q")
    sensing = SensingAction("sense")
    sensing.add_observed_fluent(Or(p, q))
    problem.add_action(sensing)
    yield problem, "sense", "sense observes (p or q), which is not a literal"

    problem, _ = flat()
    level = problem.add_fluent("level", IntType(), default_initial_value=0)
    sensing = SensingAction("sense")
    sensing.add_observed_fluent(level())
    problem.add_action(sensing)
    yield problem, "sense", "sense observes level, which is not a literal"

    problem, (p,) = flat("p")
    sensing = SensingAction("sense")
    sensing.add_observed_fluent(p)
    sensing.add_effect(p, False, p)
    problem.add_action(sensing)
    yield problem, "sense", "the sensing action sense has effects"

    problem, _ = flat()
    problem.add_action(InstantaneousAction("sense", amount=IntType(0, 3)))
    yield problem, "sense 1", "a parameter of type integer[0, 3] is not supported"


@pytest.mark.parametrize(("problem", "call", "reason"), list(unsupported_problems()))
def test_unsupported_problem_is_inconclusive(problem: ContingentProblem, call: str, reason: str) -> None:
    verdict = validate(problem, chain(call))
    assert verdict.result == "inconclusive"
    assert reason in verdict.reason


def test_solver_that_gives_up_is_inconclusive(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(z3.Solver, "check", lambda self, *assumptions: z3.unknown)
    verdict = validate(rooms(), chain("enter r1"))
    assert verdict.result == "inconclusive"
    assert "the solver gave up" in verdict.reason


def test_command_line(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    (tmp_path / "run.json").write_text(json.dumps({"plan": chain("leave", "enter r1").to_json()}))
    builder = f"{rooms.__module__}:rooms"
    monkeypatch.setattr(sys, "argv", ["validator", "--builder", builder, str(tmp_path / "run.json")])
    main()
    verdict = json.loads(capsys.readouterr().out)
    assert (verdict["result"], verdict["witness"]) == ("invalid", ["open r2"])
    assert verdict["reason"] == "at node 1, enter(r1), the precondition open(room) can be false"


# Random problems and plans, compared with an execution of the plan in every initial world.


def holds(expression: FNode, world: frozenset[str]) -> bool:
    if expression.is_fluent_exp():
        return str(expression) in world
    if expression.is_not():
        return not holds(expression.arg(0), world)
    results = [holds(argument, world) for argument in expression.args]
    if expression.is_implies():
        return results[1] or not results[0]
    if expression.is_iff():
        return results[0] == results[1]
    return all(results) if expression.is_and() else any(results) if expression.is_or() else expression.is_true()


def succeeds(problem: ContingentProblem, plan: PlanGraph, world: frozenset[str]) -> bool:
    index: int | None = 0
    while index is not None:
        node = plan.nodes[index]
        action = problem.action(node.action)
        assert isinstance(action, InstantaneousAction)
        if not all(holds(precondition, world) for precondition in action.preconditions):
            return False
        taken = [e for e in action.effects if holds(e.condition, world)]
        deleted = {str(e.fluent) for e in taken if e.value.is_false()}
        world = (world - deleted) | {str(e.fluent) for e in taken if e.value.is_true()}
        matching = [e.target for e in node.edges if all((a[0] in world) == value for a, value in e.observation)]
        index = matching[0] if matching else None
    return all(holds(goal, world) for goal in problem.goals)


def random_case(choose: random.Random) -> tuple[ContingentProblem, PlanGraph]:
    problem, atoms = flat("p", "q", "r", "s")

    def literal() -> FNode:
        atom = choose.choice(atoms)
        return atom if choose.random() < 0.5 else Not(atom)

    def condition() -> FNode:
        if choose.random() < 0.2:
            return choose.choice([Iff, Implies])(literal(), literal())
        return choose.choice([And, Or])(literal() for _ in range(choose.randint(1, 3)))

    for atom in atoms:
        problem.set_initial_value(atom, choose.random() < 0.5)
    for _ in range(choose.randint(1, 2)):
        problem.add_or_initial_constraint([literal() for _ in range(choose.randint(2, 3))])
    for _ in range(choose.choice([0, 1, 1, 2])):
        problem.add_oneof_initial_constraint([literal(), literal(), condition()][: choose.randint(2, 3)])
    observed = []
    for number in range(4):
        action = InstantaneousAction(f"act{number}")
        sensing = SensingAction(f"sense{number}")
        for step in (action, sensing):
            for _ in range(choose.choice([0] * 7 + [1, 2])):
                step.add_precondition(condition())
        for atom in choose.sample(atoms, 2):
            for value in choose.choices([True, False], k=choose.randint(1, 4)):
                action.add_effect(atom, value, condition())
        observed.append(choose.sample(atoms, choose.choice([1, 1, 2])))
        for atom in observed[-1]:
            sensing.add_observed_fluent(atom if choose.random() < 0.5 else Not(atom))
        problem.add_actions([action, sensing])
    for _ in range(choose.choice([1, 1, 2])):
        problem.add_goal(condition())

    size = choose.randint(1, 9)
    nodes = []
    for index in range(size):
        number = choose.randrange(4)
        later = [t for t in range(index + 1, size) for _ in range(size - t)]
        if choose.random() < 0.5:
            edges = [Edge((), choose.choice(later))] if later else []
            nodes.append(PlanNode(f"act{number}", (), edges))
        else:
            keys = [(str(atom),) for atom in observed[number]]
            outcomes = itertools.product([True, False], repeat=len(keys))
            taken = [outcome for outcome in outcomes if later and choose.random() < 0.9]
            edges = [Edge(tuple(zip(keys, outcome, strict=True)), choose.choice(later)) for outcome in taken]
            nodes.append(PlanNode(f"sense{number}", (), edges))
    return problem, PlanGraph(nodes)


@pytest.mark.parametrize("seed", range(10))
def test_agrees_with_execution_in_every_world(seed: int) -> None:
    choose = random.Random(seed)
    for _ in range(40):
        problem, plan = random_case(choose)
        members = [m for c in [*problem.or_constraints, *problem.oneof_constraints] for m in c]
        hidden = {str(fluent) for member in members for fluent in fluents_in(member)}
        known = {str(atom) for atom, value in problem.explicit_initial_values.items() if value.is_true()} - hidden
        possible = [
            world
            for size in range(len(hidden) + 1)
            for subset in itertools.combinations(sorted(hidden), size)
            if is_initial(problem, world := frozenset(known | set(subset)))
        ]
        verdict = validate(problem, plan)
        if not possible:
            assert verdict.result == "inconclusive"
            continue
        failing = [world for world in possible if not succeeds(problem, plan, world)]
        assert verdict.result == ("invalid" if failing else "valid")
        if failing:
            assert verdict.witness is not None
            assert frozenset(known | set(verdict.witness)) in failing


def fluents_in(expression: FNode) -> set[FNode]:
    if expression.is_fluent_exp():
        return {expression}
    return {fluent for argument in expression.args for fluent in fluents_in(argument)}


def is_initial(problem: ContingentProblem, world: frozenset[str]) -> bool:
    return all(any(holds(m, world) for m in c) for c in problem.or_constraints) and all(
        sum(holds(m, world) for m in c) == 1 for c in problem.oneof_constraints
    )
