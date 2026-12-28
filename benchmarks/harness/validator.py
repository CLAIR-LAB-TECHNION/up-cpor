# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact validation of contingent plans, independent of any planner.

A plan is valid if, from every initial world, every action it executes is applicable and the goal holds where the
execution ends. The structure of the plan is checked first. Then the plan is executed symbolically, once for all
worlds: the atoms whose initial value is hidden are Boolean variables, and at every node each atom is a formula over
them. A node that several branches share is visited once, with the union of the worlds that reach it.
"""

from __future__ import annotations

import argparse
import itertools
import json
from collections.abc import Iterable, Iterator
from contextlib import contextmanager
from dataclasses import asdict, dataclass
from typing import TYPE_CHECKING, TypeAlias

import z3
from unified_planning.model import InstantaneousAction
from unified_planning.model.contingent import SensingAction
from unified_planning.model.fluent import get_all_fluent_exp

from harness.manifest import add_source_arguments, load_problem
from harness.plan_graph import Atom, Edge, PlanGraph

if TYPE_CHECKING:
    from unified_planning.model import FNode, Type, Variable
    from unified_planning.model.contingent import ContingentProblem
    from unified_planning.plans import ContingentPlan

Formula: TypeAlias = "bool | z3.BoolRef"
State = dict[Atom, Formula]
"""The values of the atoms that may differ from their initial value."""
Binding: TypeAlias = "dict[FNode, str]"
"""The objects that parameters and variables stand for. Two of them can have the same name and different types."""


@dataclass(frozen=True)
class Verdict:
    """`result` is "valid", "invalid" or "inconclusive".

    The reason starts with "malformed" if the structure of the plan is wrong. Otherwise `witness` names the hidden atoms
    that are true in an initial world in which the plan fails.
    """

    result: str
    reason: str = ""
    witness: tuple[str, ...] | None = None


def validate(problem: ContingentProblem, plan: ContingentPlan | PlanGraph) -> Verdict:
    """Validate `plan` for `problem`. Inconclusive means that `reason` prevented an exact answer."""
    graph = plan if isinstance(plan, PlanGraph) else PlanGraph.from_plan(plan)
    try:
        _Validation(_GroundSemantics(problem), graph).run()
    except _Invalid as failure:
        return Verdict("invalid", failure.reason, failure.witness)
    except _Inconclusive as obstacle:
        return Verdict("inconclusive", str(obstacle))
    return Verdict("valid")


class _Invalid(Exception):
    def __init__(self, reason: str, witness: tuple[str, ...] | None = None) -> None:
        self.reason = reason
        self.witness = witness


class _Malformed(_Invalid):
    def __init__(self, reason: str) -> None:
        super().__init__(f"malformed: {reason}")


class _Inconclusive(Exception):
    pass


def _and(formulas: Iterable[Formula]) -> Formula:
    rest: list[z3.BoolRef] = []
    for formula in formulas:
        if formula is False:
            return False
        if formula is not True:
            rest.append(formula)
    if not rest:
        return True
    return rest[0] if len(rest) == 1 else z3.And(rest)


def _not(formula: Formula) -> Formula:
    return not formula if isinstance(formula, bool) else z3.Not(formula)


def _or(formulas: Iterable[Formula]) -> Formula:
    rest: list[z3.BoolRef] = []
    for formula in formulas:
        if formula is True:
            return True
        if formula is not False:
            rest.append(formula)
    if not rest:
        return False
    return rest[0] if len(rest) == 1 else z3.Or(rest)


def _term(formula: Formula) -> z3.BoolRef:
    return z3.BoolVal(formula) if isinstance(formula, bool) else formula


class _GroundSemantics:
    """The initial worlds of a problem, and the meaning of its expressions and actions."""

    def __init__(self, problem: ContingentProblem) -> None:
        for feature in ("trajectory constraints", "timed goals", "timed effects", "events", "processes"):
            if getattr(problem, feature.replace(" ", "_")):
                raise _Inconclusive(f"{feature} are not supported")
        self.problem = problem
        self.manager = problem.environment.expression_manager
        self.actions: dict[str, InstantaneousAction] = {}
        for action in problem.actions:
            if not isinstance(action, InstantaneousAction) or action.simulated_effect is not None:
                raise _Inconclusive(f"{action.name} is not an instantaneous action with explicit effects")
            self.actions[action.name] = action
        self._objects: dict[Type, tuple[str, ...]] = {}
        constraints = itertools.chain(problem.or_constraints, problem.oneof_constraints)
        members = itertools.chain.from_iterable(constraints)
        self.hidden = {atom: z3.Bool(repr(atom)) for member in members for atom in self._atoms(member, {})}
        self.initial: State = dict(self.hidden)
        for fluent in problem.fluents:
            if not fluent.type.is_bool_type():
                continue
            for expression in get_all_fluent_exp(problem, fluent):
                atom = self.atom(expression, {})
                if atom in self.hidden:
                    continue
                value = problem.initial_value(expression)
                if value is None:
                    raise _Inconclusive(f"{expression} has no initial value")
                if not value.is_bool_constant():
                    raise _Inconclusive(f"the initial value of {expression} is {value}")
                if value.is_true():
                    self.initial[atom] = True

    def initial_constraints(self) -> Iterator[z3.BoolRef]:
        for constraint in self.problem.or_constraints:
            yield _term(_or(self.evaluate(member, {}, {}) for member in constraint))
        for constraint in self.problem.oneof_constraints:
            yield z3.PbEq([(_term(self.evaluate(member, {}, {})), 1) for member in constraint], 1)

    def objects(self, type_: Type) -> tuple[str, ...]:
        if type_ not in self._objects:
            if not type_.is_user_type():
                raise _Inconclusive(f"a parameter of type {type_} is not supported")
            self._objects[type_] = tuple(o.name for o in self.problem.objects(type_))
        return self._objects[type_]

    def atom(self, expression: FNode, binding: Binding) -> Atom:
        return (expression.fluent().name, *(self._object(argument, binding) for argument in expression.args))

    def _object(self, expression: FNode, binding: Binding) -> str:
        if expression in binding:
            return binding[expression]
        if expression.is_object_exp():
            return str(expression.object().name)
        raise _Inconclusive(f"the term {expression} is not supported")

    def _instances(self, variables: Iterable[Variable], binding: Binding) -> Iterator[Binding]:
        """`binding`, extended by every assignment of objects to `variables`."""
        terms = [self.manager.VariableExp(variable) for variable in variables]
        for objects in itertools.product(*(self.objects(term.type) for term in terms)):
            yield {**binding, **dict(zip(terms, objects, strict=True))}

    def _atoms(self, expression: FNode, binding: Binding) -> Iterator[Atom]:
        """The atoms that occur in `expression`."""
        if expression.is_fluent_exp():
            yield self.atom(expression, binding)
            return
        quantified = expression.is_forall() or expression.is_exists()
        for instance in self._instances(expression.variables(), binding) if quantified else [binding]:
            for argument in expression.args:
                yield from self._atoms(argument, instance)

    def value(self, atom: Atom, state: State) -> Formula:
        return state[atom] if atom in state else self.initial.get(atom, False)

    def evaluate(self, expression: FNode, state: State, binding: Binding) -> Formula:
        """The condition on the hidden atoms under which `expression` holds in `state`."""
        arguments = expression.args
        if expression.is_bool_constant():
            return bool(expression.bool_constant_value())
        if expression.is_fluent_exp() and expression.fluent().type.is_bool_type():
            return self.value(self.atom(expression, binding), state)
        if expression.is_and():
            return _and(self.evaluate(a, state, binding) for a in arguments)
        if expression.is_or():
            return _or(self.evaluate(a, state, binding) for a in arguments)
        if expression.is_not():
            return _not(self.evaluate(arguments[0], state, binding))
        if expression.is_implies():
            left, right = (self.evaluate(a, state, binding) for a in arguments)
            return _or([_not(left), right])
        if expression.is_iff():
            left, right = (self.evaluate(a, state, binding) for a in arguments)
            return _or([_and([left, right]), _and([_not(left), _not(right)])])
        if expression.is_equals():
            return self._object(arguments[0], binding) == self._object(arguments[1], binding)
        if expression.is_forall():
            instances = self._instances(expression.variables(), binding)
            return _and(self.evaluate(arguments[0], state, b) for b in instances)
        if expression.is_exists():
            instances = self._instances(expression.variables(), binding)
            return _or(self.evaluate(arguments[0], state, b) for b in instances)
        raise _Inconclusive(f"the expression {expression} is not supported")

    def successor(self, action: InstantaneousAction, binding: Binding, state: State) -> State:
        """The state after `action`. An atom that is both added and deleted becomes true."""
        added: dict[Atom, list[Formula]] = {}
        deleted: dict[Atom, list[Formula]] = {}
        for effect in action.effects:
            if not effect.is_assignment():
                raise _Inconclusive(f"the effect {effect} is not supported")
            for instance in self._instances(effect.forall, binding):
                happens = self.evaluate(effect.condition, state, instance)
                value = self.evaluate(effect.value, state, instance)
                for conditions, condition in ((added, _and([happens, value])), (deleted, _and([happens, _not(value)]))):
                    if condition is not False:
                        conditions.setdefault(self.atom(effect.fluent, instance), []).append(condition)
        changes = {
            atom: _or([*added.get(atom, []), _and([self.value(atom, state), _not(_or(deleted.get(atom, [])))])])
            for atom in (*added, *deleted)
        }
        return {**state, **changes} if changes else state

    def observed(self, action: InstantaneousAction, binding: Binding) -> set[Atom]:
        """The atoms whose values `action` reveals; none for an ordinary action."""
        if not isinstance(action, SensingAction):
            return set()
        if action.effects:
            raise _Inconclusive(f"the sensing action {action.name} has effects")
        fluents = [e.arg(0) if e.is_not() else e for e in action.observed_fluents]
        for fluent in fluents:
            if not fluent.is_fluent_exp() or not fluent.fluent().type.is_bool_type():
                raise _Inconclusive(f"{action.name} observes {fluent}, which is not a literal")
        return {self.atom(fluent, binding) for fluent in fluents}


class _Validation:
    """The symbolic execution of one plan."""

    def __init__(self, semantics: _GroundSemantics, graph: PlanGraph) -> None:
        self._semantics = semantics
        self._nodes = graph.nodes
        self._solver = z3.Solver()
        self._solver.add(*semantics.initial_constraints())

    def run(self) -> None:
        """Raise `_Invalid` or `_Inconclusive` unless the plan is valid."""
        steps = [self._resolve(index) for index in range(len(self._nodes))]
        order = self._topological_order()
        if not self._possible(True):
            raise _Inconclusive("no initial state satisfies the initial constraints")
        if not order:
            self._require_goal(True, {}, "the plan is empty and")
        reaching: dict[int, list[tuple[Formula, State]]] = {0: [(True, {})]}
        for index in order:
            if index not in reaching:
                continue
            worlds, state = self._merge(reaching.pop(index))
            action, binding = steps[index]
            for precondition in action.preconditions:
                self._require(precondition, binding, worlds, state, f"at {self._describe(index)}, the precondition")
            state = self._semantics.successor(action, binding, state)
            ending = worlds
            for edge in self._nodes[index].edges:
                taken = self._condition(edge, state)
                ending = _and([ending, _not(taken)])
                arriving = _and([worlds, taken])
                if self._possible(arriving):
                    reaching.setdefault(edge.target, []).append((arriving, state))
            self._require_goal(ending, state, f"the plan ends after {self._describe(index)} and")

    def _describe(self, index: int) -> str:
        node = self._nodes[index]
        return f"node {index}, {node.action}({', '.join(node.parameters)})"

    def _resolve(self, index: int) -> tuple[InstantaneousAction, Binding]:
        """The action of a node and its parameters, after checking them and the edges."""
        node = self._nodes[index]
        action = self._semantics.actions.get(node.action)
        if action is None:
            raise _Malformed(f"{self._describe(index)}: unknown action")
        if len(node.parameters) != len(action.parameters):
            raise _Malformed(f"{self._describe(index)}: {len(action.parameters)} parameters expected")
        for parameter, value in zip(action.parameters, node.parameters, strict=True):
            if value not in self._semantics.objects(parameter.type):
                raise _Malformed(f"{self._describe(index)}: {value} is not an object of type {parameter.type}")
        parameters = map(self._semantics.manager.ParameterExp, action.parameters)
        binding = dict(zip(parameters, node.parameters, strict=True))
        observed = self._semantics.observed(action, binding)
        if any(sorted(atom for atom, _ in edge.observation) != sorted(observed) for edge in node.edges):
            raise _Malformed(f"{self._describe(index)}: a child is not keyed by what the action observes")
        outcomes = [dict(edge.observation) for edge in node.edges]
        if any(not isinstance(value, bool) for outcome in outcomes for value in outcome.values()):
            raise _Malformed(f"{self._describe(index)}: a child is keyed by a value that is not a Boolean constant")
        if any(a == b for a, b in itertools.combinations(outcomes, 2)):
            raise _Malformed(f"{self._describe(index)}: two children for the same outcome")
        if any(edge.target not in range(len(self._nodes)) for edge in node.edges):
            raise _Malformed(f"{self._describe(index)}: a child is not a node of the plan")
        return action, binding

    def _topological_order(self) -> list[int]:
        """The nodes that the root reaches, each after all its predecessors."""
        if not self._nodes:
            return []
        finished: dict[int, bool] = {0: False}
        postorder = []
        path = [(0, iter(self._nodes[0].edges))]
        while path:
            index, edges = path[-1]
            edge = next(edges, None)
            if edge is None:
                path.pop()
                finished[index] = True
                postorder.append(index)
            elif edge.target not in finished:
                finished[edge.target] = False
                path.append((edge.target, iter(self._nodes[edge.target].edges)))
            elif not finished[edge.target]:
                raise _Malformed(f"{self._describe(edge.target)} is on a cycle")
        return postorder[::-1]

    def _merge(self, arrivals: list[tuple[Formula, State]]) -> tuple[Formula, State]:
        """The union of disjoint sets of worlds, and the state that agrees with each of them on its worlds."""
        worlds, state = arrivals[-1]
        for other_worlds, other_state in arrivals[-2::-1]:
            merged = {}
            for atom in {**state, **other_state}:
                value, other = (self._semantics.value(atom, s) for s in (state, other_state))
                same = _term(value).eq(_term(other))
                merged[atom] = value if same else z3.If(_term(other_worlds), _term(other), _term(value))
            worlds, state = _or([other_worlds, worlds]), merged
        return worlds, state

    def _condition(self, edge: Edge, state: State) -> Formula:
        values = ((self._semantics.value(atom, state), expected) for atom, expected in edge.observation)
        return _and(value if expected else _not(value) for value, expected in values)

    def _require_goal(self, worlds: Formula, state: State, context: str) -> None:
        for goal in self._semantics.problem.goals:
            self._require(goal, {}, worlds, state, f"{context} the goal")

    def _require(self, expression: FNode, binding: Binding, worlds: Formula, state: State, context: str) -> None:
        """Check that `expression` holds in all of `worlds`."""
        exceptions = _and([worlds, _not(self._semantics.evaluate(expression, state, binding))])
        with self._restricted_to(exceptions) as possible:
            if possible:
                raise _Invalid(f"{context} {expression} can be false", self._world())

    def _possible(self, worlds: Formula) -> bool:
        """Whether an initial world satisfies `worlds`."""
        with self._restricted_to(worlds) as possible:
            return possible

    @contextmanager
    def _restricted_to(self, worlds: Formula) -> Iterator[bool]:
        """Let the solver consider only `worlds` during the context. The value tells whether there is one."""
        if worlds is False:
            yield False
            return
        self._solver.push()
        try:
            self._solver.add(_term(worlds))
            answer = self._solver.check()
            if answer == z3.unknown:
                raise _Inconclusive(f"the solver gave up: {self._solver.reason_unknown()}")
            yield answer == z3.sat
        finally:
            self._solver.pop()

    def _world(self) -> tuple[str, ...]:
        """The hidden atoms that are true in the initial world that the solver has just found."""
        model = self._solver.model()
        return tuple(" ".join(atom) for atom, variable in self._semantics.hidden.items() if z3.is_true(model[variable]))


def main() -> None:
    """Write the verdict on the plan of a stored run as JSON."""
    parser = argparse.ArgumentParser(description=main.__doc__)
    add_source_arguments(parser)
    parser.add_argument("run", type=argparse.FileType(), help="the JSON file of a run that found a plan")
    parser.add_argument("--out", type=argparse.FileType("w"), default="-", help="by default the standard output")
    arguments = parser.parse_args()
    graph = PlanGraph.from_json(json.load(arguments.run)["plan"])
    json.dump(asdict(validate(load_problem(arguments), graph)), arguments.out)


if __name__ == "__main__":
    main()
