# SPDX-License-Identifier: GPL-3.0-or-later
"""Grounding: the ground problem means what the original one means to unified-planning."""

import os
import re
import subprocess
import sys
from collections import OrderedDict
from collections.abc import Callable
from itertools import compress, product
from pathlib import Path
from typing import Any, TypeVar

import pytest
from hypothesis import example, given, settings
from hypothesis import strategies as st
from unified_planning.engines import UPSequentialSimulator
from unified_planning.engines.compilers import Ks0Compiler
from unified_planning.environment import Environment
from unified_planning.exceptions import UPUsageError
from unified_planning.io import PDDLReader
from unified_planning.model import FNode, UPState
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.model.walkers import StateEvaluator
from unified_planning.plans import ActionInstance
from unified_planning.shortcuts import (
    FALSE,
    LE,
    TRUE,
    And,
    Bool,
    BoolType,
    DurativeAction,
    Equals,
    Exists,
    Fluent,
    Forall,
    Iff,
    Implies,
    InstantaneousAction,
    Int,
    IntType,
    MinimizeActionCosts,
    Not,
    Object,
    Or,
    Problem,
    UserType,
    Variable,
)

import up_cpor
from up_cpor import _core, grounding
from up_cpor._core import Literal, State, UnsupportedProblem
from up_cpor.grounding import GroundProblem

THING = UserType("thing")
A, B = Object("a", THING), Object("b", THING)
P, Q, R = Fluent("p", x=THING), Fluent("q", x=THING), Fluent("r")
LINK, MARK, OPEN = Fluent("link", x=THING, y=THING), Fluent("mark", x=THING), Fluent("open")
ProblemT = TypeVar("ProblemT", bound=Problem)
ATOMS = [P(A), P(B), Q(A), Q(B), R()]
V, Y, Z = (Variable(name, THING) for name in ("v", "y", "z"))
PART = UserType("part", THING)
GHOST = UserType("ghost")  # a type without objects
SEEN, G = Fluent("seen", x=GHOST), Variable("g", GHOST)


def ground(problem: Problem) -> GroundProblem:
    return grounding.ground(problem, _core.Run().deadline)


class Countdown:
    """A deadline that has passed after a number of checks."""

    def __init__(self, checks: int):
        self.checks = checks

    def check(self) -> None:
        self.checks -= 1
        if self.checks < 0:
            raise _core.Interrupted


def small(problem: ProblemT, p_default: bool = False) -> ProblemT:
    """An action `reset` changes the fluents p, q and r. The static atoms link(a, b), link(b, b), mark(a) and open
    hold."""
    problem.add_objects([A, B])
    problem.add_fluent(P, default_initial_value=p_default)
    problem.add_fluent(Q, default_initial_value=False)
    problem.add_fluent(R, default_initial_value=False)
    problem.add_fluent(SEEN, default_initial_value=False)
    problem.add_fluent(LINK)
    problem.add_fluent(MARK, default_initial_value=True)
    problem.add_fluent(OPEN, default_initial_value=True)
    for x, y in product((A, B), repeat=2):
        problem.set_initial_value(LINK(x, y), y == B)
    problem.set_initial_value(MARK(B), False)
    reset = InstantaneousAction("reset", x=THING)
    for atom in (P(reset.x), Q(reset.x), R()):
        reset.add_effect(atom, False)
    problem.add_action(reset)
    return problem


def observed_by(instance: ActionInstance) -> FNode | None:
    """The fluent that the action observes, whether it is declared to observe this or its negation."""
    action = instance.action
    if not isinstance(action, SensingAction):
        return None
    [literal] = action.observed_fluents
    objects: Any = dict(zip(action.parameters, instance.actual_parameters, strict=True))
    return (literal.arg(0) if literal.is_not() else literal).substitute(objects)


def assert_same_semantics(problem: Problem, keep_known_observations: bool = False) -> None:
    """In every state, the goal has the same value, and the same actions are applicable, have the same successors and
    observe the same.

    Every fact varies, except for those that are kept for the actions that observe them. An atom that does not vary
    always has its initial value."""
    result = grounding.ground(problem, keep_known_observations=keep_known_observations)
    core = result.core
    written = {write.fact for action in core.actions for write in action.writes}
    choices = [
        [value for value in (False, True) if fact in written or Literal(fact, not value) not in core.known]
        for fact in range(len(result.fluents))
    ]
    assert keep_known_observations or all(len(values) == 2 for values in choices)
    simulator = UPSequentialSimulator(problem, error_on_failed_checks=False)
    initial_values = problem.initial_values
    for values in product(*choices):
        state = State(values)
        original = UPState(
            initial_values | {f: TRUE() if v else FALSE() for f, v in zip(result.fluents, values, strict=True)}, problem
        )
        assert core.holds(core.goal, state) == simulator.is_goal(original)
        for action in problem.actions:
            for objects in product(*(problem.objects(p.type) for p in action.parameters)):
                instance = action(*objects)
                number = result.number_of(instance)
                observed = observed_by(instance)
                if observed is not None and observed not in result.facts and not keep_known_observations:
                    assert number is None  # it tells nothing
                    continue
                applicable = simulator.is_applicable(original, instance)
                assert (number is not None and core.holds(core.actions[number].precondition, state)) == applicable
                if applicable:
                    assert core.actions[number].observed == (None if observed is None else result.facts[observed])
                    successor = simulator.apply_unsafe(original, instance)
                    after = core.progress(number, state)
                    for fluent, value in initial_values.items():
                        fact = result.facts.get(fluent)
                        expected = value.is_true() if fact is None else after[fact]
                        assert successor.get_value(fluent).is_true() == expected


CONDITIONS = {
    "and": lambda x: And(P(x), Q(x)),
    "or": lambda x: Or(P(x), Q(x), R()),
    "not": lambda x: Not(P(x)),
    "implies": lambda x: Implies(P(x), Q(x)),
    "iff": lambda x: Iff(P(x), Q(x)),
    "not over every connective": lambda x: Not(Iff(Implies(P(x), R()), And(Not(Q(x)), Or(R(), P(x))))),
    "equality": lambda x: Or(Equals(x, A), P(x)),
    "inequality": lambda x: And(Not(Equals(x, A)), P(A)),
    "constants": lambda x: And(Or(FALSE(), P(x)), Implies(FALSE(), Q(x)), TRUE(), Or(TRUE(), Q(x))),
    "false": lambda x: Or(FALSE(), And(P(x), FALSE())),
    "static atoms": lambda x: Or(And(MARK(x), OPEN(), P(x)), And(Not(MARK(x)), Q(x))),
    "repeated static term": lambda x: And(LINK(x, x), P(x)),
    "exists": lambda x: Exists(And(P(Y), Not(Equals(x, Y))), Y),
    "exists over a static atom": lambda x: Exists(And(LINK(x, Y), P(Y)), Y),
    "forall": lambda x: Forall(Or(P(Y), Equals(x, Y)), Y),
    "forall over a static atom": lambda x: Or(R(), Forall(And(LINK(x, Y), P(Y)), Y)),
    "not over quantifiers": lambda x: Not(Forall(Exists(And(LINK(Y, Z), Iff(P(Z), Q(Y))), Z), Y)),
    "two variables": lambda x: Exists(And(P(Y), Q(Z), LINK(Y, Z), LINK(x, Z)), Y, Z),
    "three variables": lambda x: Forall(Or(P(Y), Q(Z), Not(LINK(x, V))), Y, Z, V),
    "two different objects": lambda x: Exists(And(P(Y), Q(Z), Not(Equals(Y, Z))), Y, Z),
    "shadowed variable": lambda x: Exists(And(P(Y), Exists(And(Q(Y), LINK(A, Y)), Y)), Y),
    "type without objects": lambda x: Or(Exists(SEEN(G), G), And(P(x), Forall(SEEN(G), G))),
}


@pytest.mark.filterwarnings("ignore:We cannot establish", "ignore:The Grounder used")
@pytest.mark.parametrize("condition", CONDITIONS.values(), ids=CONDITIONS)
def test_conditions(condition):
    """Each stands wherever one can: in a goal, in the preconditions of an action and, negated, of a sensing action, and
    in effects as their condition and as their value, there also about the objects of the effect."""
    problem = small(ContingentProblem())
    act = InstantaneousAction("act", x=THING)
    act.add_precondition(condition(act.x))
    act.add_effect(R, True)
    look = SensingAction("look", x=THING)
    look.add_precondition(Not(condition(look.x)))
    look.add_observed_fluent(R())
    change = InstantaneousAction("change", x=THING)
    change.add_effect(P(change.x), condition(change.x))
    change.add_effect(Q(change.x), True, condition(change.x))
    w = Variable("w", THING)
    change_all = InstantaneousAction("change_all")
    change_all.add_effect(P(w), True, condition(w), [w])
    change_all.add_effect(Q(w), condition(w), Not(R()), [w])
    problem.add_actions([act, look, change, change_all])
    problem.add_goal(Not(R()))
    problem.add_goal(condition(B))
    assert_same_semantics(problem)


@pytest.mark.parametrize("body", [OPEN(), Not(OPEN()), R()], ids=["true", "false", "either"])
@pytest.mark.parametrize(("quantifier", "value"), [(Exists, False), (Forall, True)])
def test_quantifiers_over_a_type_without_objects(quantifier, value, body):
    """What holds for some object is false and what holds for all is true, also if it is not about them."""
    problem = small(ContingentProblem())
    formula = quantifier(body, G)
    act = InstantaneousAction("act")
    act.add_precondition(formula)
    change = InstantaneousAction("change")
    change.add_effect(R, True, formula)
    problem.add_actions([act, change])
    problem.add_goal(formula)
    core = ground(problem).core
    assert core.postfix(core.goal) == [_core.conjunction_token(0) if value else _core.disjunction_token(0)]
    assert ("act" in [action.name for action in core.actions]) == value
    assert bool(core.actions[-1].writes) == value
    problem.add_or_initial_constraint([formula])
    assert len(initial_states(problem)) == value


# The names of the parameters of a sensing action, and what it observes.
SENSORS: dict[str, tuple[str, Callable[..., FNode]]] = {
    "no parameters": ("", lambda: LINK(B, A)),
    "one parameter": ("x", lambda x: P(x)),
    "two parameters": ("xy", lambda x, y: LINK(x, y)),
    "two parameters in the other order": ("xy", lambda x, y: LINK(y, x)),
    "the same parameter twice": ("x", lambda x: LINK(x, x)),
    "a parameter and a constant": ("x", lambda x: LINK(x, B)),
    "one of two parameters": ("xy", lambda x, y: P(y)),
}


@pytest.mark.filterwarnings("ignore:We cannot establish", "ignore:The Grounder used")
@pytest.mark.parametrize("is_negated", [False, True], ids=["fluent", "negated fluent"])
@pytest.mark.parametrize(("names", "fluent"), SENSORS.values(), ids=SENSORS)
def test_sensing_actions(names, fluent, is_negated):
    """With and without preconditions about what varies and what does not. Of the links, one is known to be there, one
    not to be there, one is unknown, and one is known until an action changes it, if there is this action."""
    for has_connect in (False, True):
        problem = ContingentProblem(initial_defaults={BoolType(): False})
        problem.add_objects([A, B])
        problem.add_fluents([P, LINK, MARK])
        problem.set_initial_value(LINK(B, B), True)
        problem.set_initial_value(MARK(A), True)
        for unknown in (P(A), P(B), LINK(B, A)):
            problem.add_unknown_initial_constraint(unknown)
        if has_connect:
            connect = InstantaneousAction("connect")
            connect.add_effect(LINK(A, B), True)
            problem.add_action(connect)
        for number, condition in enumerate((lambda *_: TRUE(), lambda *xs: And(map(P, xs)), lambda x, *_: MARK(x))):
            look = SensingAction(f"look{number}", OrderedDict((name, THING) for name in names))
            observed = fluent(*look.parameters)
            look.add_observed_fluent(Not(observed) if is_negated else observed)
            objects: Any = look.parameters or [B]
            look.add_precondition(condition(*objects))
            problem.add_action(look)
        for keep_known_observations in (False, True):
            assert_same_semantics(problem, keep_known_observations)
        for instance in grounding.ground(problem, keep_known_observations=True).actions[has_connect:]:
            for value, constant in ((False, FALSE()), (True, TRUE())):
                assert grounding.observation(instance, value) == {observed_by(instance): constant}
                assert grounding.observed_value(instance, {observed_by(instance): constant}) is value


EFFECTS = {
    "conditional": lambda x: [(P(x), True, Q(x)), (Q(x), False, Or(R(), P(A)))],
    "unconditional and conditional": lambda x: [(P(x), True), (Q(x), True, R())],
    "add and delete": lambda x: [(P(x), False), (P(A), True)],
    "add and delete under conditions": lambda x: [(R(), True, P(x)), (R(), False, Q(x))],
    "either of two conditions": lambda x: [(R(), True, P(x)), (R(), True, Q(x))],
    "shared condition": lambda x: [(P(x), True, And(R(), Q(x))), (Q(x), True, And(R(), P(x)))],
    "value": lambda x: [(P(x), Or(P(B), Q(B))), (P(B), P(x))],
    "value under a condition": lambda x: [(R(), Iff(P(x), MARK(x)), Not(Q(x)))],
    "static condition": lambda x: [(P(x), True, MARK(x)), (Q(x), True, Not(MARK(x)))],
    "forall": lambda x: [(P(Y), False, Not(Equals(x, Y)), [Y])],
    "forall over a static atom": lambda x: [(Q(Y), P(Y), And(LINK(x, Y), Not(R())), [Y])],
    "forall with a static value": lambda x: [(P(Y), MARK(Y), Q(x), [Y])],
    "forall over two variables": lambda x: [(P(Y), True, And(LINK(Y, Z), Q(Z)), [Y, Z])],
    "forall over three variables": lambda x: [(P(Y), False, And(P(Z), LINK(x, Z), Q(V)), [Y, Z, V])],
    "fluent that only a forall changes": lambda x: [(MARK(Y), P(x), Not(R()), [Y]), (R(), True, MARK(x))],
    "quantified conditions": lambda x: [(R(), True, Exists(And(P(Y), Q(Y)), Y)), (P(x), False, Forall(Q(Y), Y))],
    "forall over a type without objects": lambda x: [(R(), True, Not(SEEN(G)), [G]), (P(x), True)],
}


@pytest.mark.parametrize("effects", EFFECTS.values(), ids=EFFECTS)
def test_effects(effects):
    problem = small(Problem())
    action = InstantaneousAction("act", x=THING)
    for effect in effects(action.x):
        action.add_effect(*effect)
    problem.add_action(action)
    assert_same_semantics(problem)


def test_all_preconditions_and_goals_count():
    problem = small(Problem())
    action = InstantaneousAction("act")
    action.add_effect(R, True)
    for condition in (P(A), Not(Q(B)), P(B), Not(R())):
        action.add_precondition(condition)
        problem.add_goal(condition)
    problem.add_action(action)
    assert_same_semantics(problem)


# Each has the value of f or its opposite if q(a) and r are false.
LEVELS = {
    "negated conjunction": lambda f: Not(And(f, Not(And(Q(A), R())))),
    "iff": lambda f: Iff(f, Q(A)),
    "part that occurs twice": lambda f: And(Or(f, Q(A)), Or(f, R())),
    "conjunction that occurs twice": lambda f: And(And(f, Not(Q(A))), And(f, Not(R()))),
}


@pytest.mark.parametrize("level", LEVELS.values(), ids=LEVELS)
def test_deep_formulas(level):
    problem = small(ContingentProblem())
    formula = P(A)
    for _ in range(3_000):
        formula = level(formula)
    problem.add_goal(formula)
    action = InstantaneousAction("act")
    action.add_precondition(formula)
    problem.add_action(action)
    problem.add_or_initial_constraint([formula])
    core = grounding.ground(problem, Countdown(300_000)).core
    for value, condition in product((False, True), (core.goal, core.actions[-1].precondition, *core.constraints)):
        assert core.holds(condition, State([value, *[False] * 4])) == value


def initial_states(problem: ContingentProblem) -> set[frozenset]:
    """The sets of facts that are true in the models of the ground problem's initial condition."""
    result = ground(problem)
    core, known = result.core, result.core.known
    choices = [
        [value for value in (False, True) if core.is_hidden(fact) or Literal(fact, value) in known]
        for fact in range(len(result.fluents))
    ]
    return {
        frozenset(compress(result.fluents, values))
        for values in product(*choices)
        if all(core.holds(constraint, State(values)) for constraint in core.constraints)
        and all(sum(values[m.fact] == m.value for m in members) == 1 for members in core.oneofs)
    }


def initial_states_by_definition(problem: ContingentProblem) -> set[frozenset]:
    """The sets of atoms that satisfy the constraints and agree with the initial value of every other atom."""
    hidden = {literal.arg(0) if literal.is_not() else literal for literal in problem.hidden_fluents}

    def is_initial(true: frozenset) -> bool:
        def holding(members):
            return sum((m.arg(0) not in true) if m.is_not() else (m in true) for m in members)

        return (
            all((atom in true) == (problem.initial_value(atom) == TRUE()) for atom in ATOMS if atom not in hidden)
            and all(holding(members) >= 1 for members in problem.or_constraints)
            and all(holding(members) == 1 for members in problem.oneof_constraints)
        )

    subsets = (frozenset(compress(ATOMS, chosen)) for chosen in product([False, True], repeat=len(ATOMS)))
    return set(filter(is_initial, subsets))


def initial_states_by_ks0(problem: ContingentProblem) -> set[frozenset]:
    """The possible initial states that unified-planning's compiler for conformant problems starts from."""
    try:
        _, states = Ks0Compiler._conformant_problem_from_contingent(problem)
    except UPUsageError as error:
        assert "found no initial state" in str(error)
        return set()
    return {frozenset(atom for atom in ATOMS if state.get_value(atom).is_true()) for state in states}


literals = st.sampled_from(ATOMS + [Not(atom) for atom in ATOMS])


@settings(max_examples=100, deadline=None)
@given(
    p_default=st.booleans(),
    values=st.dictionaries(st.sampled_from(ATOMS), st.booleans()),
    ors=st.lists(st.lists(literals, max_size=3), max_size=3),
    oneofs=st.lists(st.lists(literals, max_size=4), max_size=2),
    unknown=st.lists(literals, max_size=2),
)
@example(p_default=False, values={P(A): True}, ors=[], oneofs=[[P(A), P(B)]], unknown=[])
@example(p_default=False, values={}, ors=[[Not(P(A)), Not(P(B)), Q(B)]], oneofs=[[Not(Q(A)), R()]], unknown=[])
def test_initial_states(p_default, values, ors, oneofs, unknown):
    problem = small(ContingentProblem(), p_default)
    for atom, value in values.items():
        problem.set_initial_value(atom, value)
    for members in ors:
        problem.add_or_initial_constraint(members)
    for members in oneofs:
        problem.add_oneof_initial_constraint(members)
    for literal in unknown:
        problem.add_unknown_initial_constraint(literal)
    expected = initial_states_by_definition(problem)
    assert initial_states(problem) == expected
    assert initial_states_by_ks0(problem) == expected


@pytest.mark.parametrize("condition", CONDITIONS.values(), ids=CONDITIONS)
def test_formulas_in_or_constraints(condition):
    """All other facts are false."""
    problem = small(ContingentProblem())
    members = [condition(A), And(condition(B), R())]
    problem.add_or_initial_constraint(members)
    result = ground(problem)
    hidden = [fluent for fluent, fact in result.facts.items() if result.core.is_hidden(fact)]
    evaluator, initial_values = StateEvaluator(problem), problem.initial_values

    def is_initial(values: tuple[bool, ...]) -> bool:
        state = UPState(initial_values | {f: Bool(value) for f, value in zip(hidden, values, strict=True)}, problem)
        return any(evaluator.evaluate(member, state).is_true() for member in members)

    assert initial_states(problem) == {
        frozenset(compress(hidden, values))
        for values in product([False, True], repeat=len(hidden))
        if is_initial(values)
    }


def test_all_atoms_of_an_or_constraint_are_hidden():
    problem = small(ContingentProblem())
    problem.add_or_initial_constraint([Forall(P(Y), Y), Implies(R(), Q(A))])
    assert initial_states(problem) == {
        true
        for values in product([False, True], repeat=len(ATOMS))
        if Q(B) not in (true := frozenset(compress(ATOMS, values)))
        and (true >= {P(A), P(B)} or R() not in true or Q(A) in true)
    }


def test_a_constraint_hides_the_atoms_of_its_ground_form():
    problem = small(ContingentProblem(), p_default=True)
    problem.add_or_initial_constraint([Forall(And(P(A), SEEN(G)), G), Exists(P(Y), Y, G)])  # has none, as there is no g
    problem.add_or_initial_constraint([TRUE(), R()])  # has r, even if any value of it will do
    assert initial_states(problem) == {frozenset({P(A), P(B)}), frozenset({P(A), P(B), R()})}
    problem.add_or_initial_constraint([TRUE(), And(R(), MARK(B), Exists(LINK(Y, Z), Y, Z))])
    assert ground(problem).fluents[5:] == [LINK(A, A), LINK(A, B), LINK(B, A), LINK(B, B), MARK(B)]


def test_only_static_atoms_known_in_every_initial_state_are_simplified_away():
    problem = small(ContingentProblem())
    problem.add_unknown_initial_constraint(LINK(B, A))
    problem.add_unknown_initial_constraint(MARK(B))
    problem.add_fluent(Fluent("s"))
    problem.add_unknown_initial_constraint(problem.fluent("s"))
    move = InstantaneousAction("move", x=THING, y=THING)
    move.add_precondition(And(LINK(move.x, move.y), P(move.x), Not(Equals(move.x, move.y))))
    move.add_effect(P(move.y), True)
    look = SensingAction("look", x=THING)
    look.add_observed_fluent(MARK(look.x))
    problem.add_actions([move, look])
    result = ground(problem)
    core = result.core
    assert core.fact_names == ["p(a)", "p(b)", "q(a)", "q(b)", "r", "link(b, a)", "mark(b)", "s"]
    assert [a.name for a in core.actions[2:]] == ["move(a, b)", "move(b, a)", "look(b)"]
    p_a, p_b, link_b_a = [Literal(result.facts[atom], True).code for atom in (P(A), P(B), LINK(B, A))]
    assert [core.postfix(a.precondition) for a in core.actions[2:4]] == [
        [p_a],
        [p_b, link_b_a, _core.conjunction_token(2)],
    ]


def test_an_action_that_observes_what_is_known_can_be_kept():
    problem = small(ContingentProblem())
    look = SensingAction("look", x=THING)
    look.add_precondition(Not(MARK(look.x)))
    look.add_observed_fluent(LINK(look.x, B))
    problem.add_action(look)
    problem.add_goal(LINK(B, B))
    assert [a.name for a in ground(problem).core.actions] == ["reset(a)", "reset(b)"]
    result = grounding.ground(problem, keep_known_observations=True)
    assert [a.name for a in result.core.actions[2:]] == ["look(b)"]
    fact = result.core.actions[-1].observed
    assert result.fluents[fact] is LINK(B, B)
    assert Literal(fact, True) in result.core.known
    assert result.core.postfix(result.core.goal) == [_core.conjunction_token(0)]  # it is a fact for that action alone


def test_reports_that_do_not_fit_the_action():
    look = SensingAction("look", to=THING, at=THING)
    look.add_observed_fluent(Not(LINK(look.at, look.to)))
    sensing, moving = ActionInstance(look, [A, B]), ActionInstance(InstantaneousAction("move"))
    assert grounding.observation(moving, None) == {}
    assert grounding.observed_value(moving, {}) is None
    wrong: list[tuple[ActionInstance, Any]] = [
        (sensing, {Not(LINK(B, A)): FALSE()}),
        (sensing, {LINK(A, B): TRUE()}),
        (sensing, {LINK(B, A): True}),
        (sensing, {}),
        (moving, {LINK(B, A): TRUE()}),
    ]
    for action, report in wrong:
        with pytest.raises(
            UPUsageError, match=f"^{re.escape(str(action))} is answered by {{.*, not by {re.escape(str(report))}$"
        ):
            grounding.observed_value(action, report)


def add_sensing_action(problem: Problem, *observations, effect=()) -> None:
    look = SensingAction("look")
    look.add_observed_fluents(observations)
    if effect:
        look.add_effect(*effect)
    problem.add_action(look)


UNSUPPORTED = {
    "numeric fluent": (lambda pr: pr.add_fluent(Fluent("n", IntType()), default_initial_value=0), "INT_FLUENTS"),
    "action costs": (
        lambda pr: pr.add_quality_metric(MinimizeActionCosts({pr.action("reset"): Int(1)})),
        "ACTIONS_COST",
    ),
    "time": (lambda pr: pr.add_action(DurativeAction("wait")), "CONTINUOUS_TIME"),
    "two features": (
        lambda pr: (pr.add_action(DurativeAction("wait")), pr.add_fluent("n", IntType(), default_initial_value=0)),
        "^unsupported features: CONTINUOUS_TIME, INT_FLUENTS",
    ),
    "comparison of numbers": (lambda pr: pr.add_goal(LE(Int(1), Int(2))), "operator LE"),
    "equality of numbers": (lambda pr: pr.add_goal(Equals(Int(1), Int(2))), "1 is used as an object|2 is used as"),
    "quantifier over numbers": (lambda pr: pr.add_goal(Exists(P(A), Variable("i", IntType(0, 2)))), "type integer"),
    "quantifier over truth values": (lambda pr: pr.add_goal(Forall(P(A), Variable("b", BoolType()))), "type bool"),
    "foreign object": (lambda pr: pr.add_goal(P(Object("a", PART))), "a is used as an object"),
    "missing initial value": (lambda pr: pr.add_fluent(Fluent("s", x=THING)), r"s\(a\) has no constant initial value"),
    "initial value that is an expression": (lambda pr: pr.set_initial_value(P(A), R()), r"p\(a\) has no constant"),
    "oneof over formulas": (lambda pr: pr.add_oneof_initial_constraint([R(), And(P(A), Q(A))]), "oneof constraint"),
    "no observation": (lambda pr: add_sensing_action(pr), "look observes 0 fluents"),
    "two observations": (lambda pr: add_sensing_action(pr, P(A), P(B)), "look observes 2 fluents"),
    "compound observation": (lambda pr: add_sensing_action(pr, Or(P(A), R())), "observation of sensing action look"),
    "sensing with an effect": (lambda pr: add_sensing_action(pr, P(A), effect=(R(), True)), "look has effects"),
    "sensing with a conditional effect": (
        lambda pr: add_sensing_action(pr, P(A), effect=(R(), True, Q(A))),
        "look has effects",
    ),
}


@pytest.mark.parametrize("change, message", UNSUPPORTED.values(), ids=UNSUPPORTED)
def test_unsupported_problems(change, message):
    problem = small(ContingentProblem())
    change(problem)
    with pytest.raises(UnsupportedProblem, match=message):
        ground(problem)


def test_undeclared_fluents_are_an_error():
    problem = small(Problem())
    problem.add_goal(And(R(), Fluent("undeclared")))
    with pytest.raises(KeyError, match="undeclared"):
        ground(problem)


def pddl_problem(domain: str, problem: str) -> ContingentProblem:
    domain = f"(define (domain d) (:requirements :adl :contingent) {domain})"
    parsed = PDDLReader(Environment()).parse_problem_string(domain, f"(define (problem p) (:domain d) {problem})")
    assert isinstance(parsed, ContingentProblem)
    return parsed


def toys() -> ContingentProblem:
    return pddl_problem(
        """(:types box ball - toy room)
           (:constants hall - room)
           (:predicates (open ?b - box) (in ?t - toy ?r - room) (door ?x ?y - room))
           (:action move :parameters (?t - toy ?x ?y - room)
            :precondition (and (in ?t ?x) (door ?x ?y)) :effect (and (in ?t ?y) (not (in ?t ?x))))
           (:action fetch :parameters (?t - toy) :precondition (and)
            :effect (forall (?r - room) (when (not (= ?r hall)) (in ?t hall))))
           (:action look :parameters (?b - box) :observe (open ?b))""",
        """(:objects small big - box red - ball den attic - room)
           (:init (oneof (in red den) (in red attic)) (unknown (open small)) (unknown (open big))
                  (oneof (door den hall) (door attic hall) (door den attic)))
           (:goal (and (exists (?r - room) (in red ?r)) (forall (?b - box) (open ?b))))""",
    )


def test_facts_and_actions_are_numbered_in_the_order_of_declaration():
    problem = toys()
    result = ground(problem)
    objects = [str(o) for o in problem.all_objects]
    assert objects == ["hall", "small", "big", "red", "den", "attic"]
    assert result.core.fact_names == [
        *("open(small)", "open(big)"),
        *(f"in({toy}, {room})" for toy in ("small", "big", "red") for room in ("hall", "den", "attic")),
        *("door(den, hall)", "door(den, attic)", "door(attic, hall)"),
    ]
    doors = [("den", "hall"), ("den", "attic"), ("attic", "hall")]
    assert [a.name for a in result.core.actions] == [
        *(f"move({toy}, {x}, {y})" for toy in ("small", "big", "red") for x, y in doors),
        *("fetch(small)", "fetch(big)", "fetch(red)"),
        *("look(small)", "look(big)"),
    ]


def test_numbers_lead_back_to_the_original_problem():
    problem = toys()
    result = ground(problem)
    assert [result.facts[fluent] for fluent in result.fluents] == list(range(len(result.core.fact_names)))
    assert [str(fluent) for fluent in result.fluents] == result.core.fact_names
    assert [str(instance) for instance in result.actions] == [a.name for a in result.core.actions]
    first = result.actions[0]
    assert first.action is problem.action("move")
    assert result.number_of(ActionInstance(first.action, first.actual_parameters)) == 0
    toy, start, end = first.actual_parameters
    assert result.number_of(ActionInstance(first.action, [toy, end, start])) is None
    small, den, hall = [parameter.object() for parameter in first.actual_parameters]
    assert small is problem.object("small") and den is problem.object("den") and hall is problem.object("hall")


def everything_in(core: _core.Problem) -> str:
    return repr(
        (
            core.fact_names,
            [(Literal(fact, True) in core.known, core.is_hidden(fact)) for fact in range(len(core.fact_names))],
            [core.postfix(constraint) for constraint in core.constraints],
            core.oneofs,
            core.postfix(core.goal),
            [(a.name, core.postfix(a.precondition), a.observed) for a in core.actions],
            [
                (w.fact, core.postfix(w.add_condition), core.postfix(w.delete_condition))
                for a in core.actions
                for w in a.writes
            ],
        )
    )


def test_every_process_grounds_a_problem_alike():
    tests, package = Path(__file__).parent, Path(up_cpor.__file__).parents[1]
    script = "import test_grounding as t; print(t.everything_in(t.ground(t.toys()).core))"
    for seed in ("1", "2"):  # of the hashes of text
        environment = os.environ | {"PYTHONPATH": str(package), "PYTHONHASHSEED": seed}
        output = subprocess.check_output([sys.executable, "-c", script], cwd=tests, env=environment, text=True)
        assert output.strip() == everything_in(ground(toys()).core)


def test_untyped_problem_with_a_predicate_that_never_holds():
    problem = pddl_problem(
        """(:predicates (room ?x) (key ?x) (lost ?x) (at ?x ?y))
           (:action find :parameters (?x ?y) :precondition (lost ?x) :effect (at ?x ?y))
           (:action put :parameters (?x ?y)
            :precondition (and (key ?x) (room ?y) (not (lost ?x))) :effect (at ?x ?y))""",
        "(:objects k r1 r2) (:init (key k) (room r1) (room r2)) (:goal (and))",
    )
    result = ground(problem)
    core = result.core
    assert [action.name for action in core.actions] == ["put(k, r1)", "put(k, r2)"]
    assert core.fact_names == ["at(k, r1)", "at(k, r2)"]
    assert all(Literal(fact, False) in core.known for fact in range(2))
    assert core.postfix(core.goal) == [_core.conjunction_token(0)]


def test_names_that_look_alike_stay_apart():
    objects = [Object(name, THING) for name in ("a", "A", "a_b", "b", "b_a")]
    fluents = [Fluent("f", x=THING, y=THING), Fluent("F", x=THING, y=THING), Fluent("f_a", x=THING, y=THING)]
    problem = ContingentProblem(initial_defaults={BoolType(): False})
    problem.add_objects(objects)
    problem.add_fluents(fluents)
    for number, fluent in enumerate(fluents):
        action = InstantaneousAction(f"add{number}", x=THING, y=THING)
        action.add_effect(fluent(action.x, action.y), True)
        problem.add_action(action)
    result = ground(problem)
    assert result.fluents == [f(x, y) for f in fluents for x in objects for y in objects]
    assert [[w.fact for w in a.writes] for a in result.core.actions] == [[fact] for fact in range(len(result.fluents))]


def chain(length: int) -> Problem:
    """Objects o0, o1, ... with a static link from each to the next and from the last one to itself."""
    objects = [Object(f"o{number}", THING) for number in range(length)]
    problem = Problem(initial_defaults={BoolType(): False})
    problem.add_objects(objects)
    problem.add_fluents([P, LINK])
    for x, y in zip(objects, [*objects[1:], objects[-1]], strict=True):
        problem.set_initial_value(LINK(x, y), True)
    return problem


def test_instantiation_follows_static_atoms():
    problem = chain(300)
    problem.add_fluent(MARK)
    # Each condition is over 27 million combinations of objects.
    jump = InstantaneousAction("jump", x=THING, z=THING, y=THING)
    jump.add_precondition(And(LINK(jump.x, jump.y), LINK(jump.y, jump.z)))
    jump.add_effect(P(jump.z), True)
    spread = InstantaneousAction("spread", x=THING)
    two_links = And(LINK(spread.x, Y), LINK(Y, Z))
    spread.add_precondition(Exists(And(two_links, Not(P(Z))), Y, Z))
    spread.add_effect(P(Z), True, two_links, [Y, Z])
    lose = InstantaneousAction("lose", x=THING, y=THING, z=THING)
    lose.add_precondition(MARK(lose.y))  # true for no object
    problem.add_actions([jump, spread, lose])
    result = grounding.ground(problem, Countdown(50_000))
    names = [str(action) for action in result.actions]
    assert names[:2] == ["jump(o0, o2, o1)", "jump(o1, o3, o2)"]
    assert names[298:301] == ["jump(o298, o299, o299)", "jump(o299, o299, o299)", "spread(o0)"]
    assert len(names) == 600
    assert [[result.core.fact_names[w.fact] for w in a.writes] for a in result.core.actions[300:302]] == [
        ["p(o2)"],
        ["p(o3)"],
    ]


def test_atoms_that_only_impossible_actions_would_write_are_static():
    problem = chain(4)
    problem.add_fluent(Q)
    meet = InstantaneousAction("meet", x=THING, y=THING)
    meet.add_precondition(And(LINK(meet.x, meet.y), P(meet.x), P(meet.y)))
    move = InstantaneousAction("move", x=THING, y=THING)
    move.add_precondition(And(LINK(move.x, move.y), P(move.x)))
    move.add_effect(P(move.y), True)
    look = SensingAction("look", x=THING)
    look.add_observed_fluent(P(look.x))
    arrive = InstantaneousAction("arrive")
    arrive.add_effect(Q(Y), True, P(Y), [Y])
    arrive.add_effect(Q(Z), True, And(LINK(Y, Z), Q(Y)), [Y, Z])
    o1 = problem.object("o1")
    leave = InstantaneousAction("leave")
    leave.add_precondition(Not(Q(o1)))
    problem.add_actions([arrive, leave, meet, move, look])
    problem.set_initial_value(Q(o1), True)
    problem.add_goal(Or(P(o1), Not(Q(o1))))
    core = ground(problem).core
    # No action writes p(o0), so that nothing can move from o0 to o1, so that none writes p(o1) and q(o1), and so on.
    assert core.fact_names == ["p(o3)", "q(o2)", "q(o3)"]
    assert [action.name for action in core.actions] == ["arrive", "meet(o3, o3)", "move(o3, o3)", "look(o3)"]
    assert core.postfix(core.goal) == [_core.disjunction_token(0)]


def test_a_static_atom_may_repeat_a_parameter():
    problem = chain(2)
    problem.add_objects([A, B])
    loop = InstantaneousAction("loop", x=THING)
    loop.add_precondition(LINK(loop.x, loop.x))
    between = problem.add_fluent("between", x=THING, y=THING, z=THING)
    for x in (A, B):
        problem.set_initial_value(between(x, A, B), True)
    leave = InstantaneousAction("leave", x=THING, y=THING)
    leave.add_precondition(between(leave.x, leave.x, leave.y))
    problem.add_actions([loop, leave])
    assert [str(action) for action in ground(problem).actions] == ["loop(o1)", "leave(a, b)"]


def test_a_static_atom_does_not_widen_a_type():
    """It can hold for objects that a parameter or variable cannot stand for."""
    problem = Problem(initial_defaults={BoolType(): True})
    c, w = problem.add_object("c", PART), Variable("w", PART)
    problem.add_object(A)
    problem.add_fluents([MARK, P])
    between = problem.add_fluent("between", x=THING, y=THING, z=THING)
    hold = InstantaneousAction("hold", x=PART)
    hold.add_precondition(between(A, hold.x, A))
    hold.add_effect(P(w), False, MARK(w), [w])
    problem.add_action(hold)
    result = ground(problem)
    assert result.fluents == [P(c)]
    assert [str(action) for action in result.actions] == ["hold(c)"]


def many_initial_values(problem: Problem) -> None:
    for x, y in product(problem.all_objects, repeat=2):
        problem.set_initial_value(LINK(x, y), True)


def many_default_values(problem: Problem) -> None:
    problem.add_fluent(Fluent("near", x=THING, y=THING, z=THING), default_initial_value=True)


def long_join(problem: Problem) -> None:
    """The links have many paths of length two, but no triangle."""
    objects = problem.all_objects
    for number, x in enumerate(objects):
        for y in objects[1 - number % 2 :: 2]:
            problem.set_initial_value(LINK(x, y), True)
    turn = InstantaneousAction("turn", x=THING, y=THING, z=THING)
    turn.add_precondition(And(LINK(turn.x, turn.y), LINK(turn.y, turn.z), LINK(turn.z, turn.x)))
    problem.add_action(turn)


def long_formula(problem: Problem) -> None:
    formula = P(A)
    for _ in range(1_000):
        formula = Not(And(formula, P(B)))
    problem.add_goal(formula)


def constraint_over_many_objects(problem: ContingentProblem) -> None:
    variables = [Variable(f"v{number}", THING) for number in range(6)]  # 729 million combinations of objects
    problem.add_or_initial_constraint([Exists(And(map(P, variables)), *variables)])


def many_actions(problem: Problem) -> None:
    problem.add_action(InstantaneousAction("wait", x=THING, y=THING))


@pytest.mark.parametrize(
    "extend, checks",
    [
        (many_initial_values, 1_700),  # each of the 900 is checked twice
        (many_default_values, 80_000),  # each of the 27,000 is checked three times
        (long_join, 1_000),
        (long_formula, 1_000),
        (constraint_over_many_objects, 1_000),
        (many_actions, 3_500),  # each of the 900 is checked four times
    ],
)
def test_the_deadline_stops_grounding(extend, checks):
    problem = ContingentProblem(initial_defaults={BoolType(): False})
    problem.add_objects([A, B, *(Object(f"o{number}", THING) for number in range(28))])
    problem.add_fluents([P, LINK])
    extend(problem)
    with pytest.raises(_core.Interrupted):
        grounding.ground(problem, Countdown(checks))
