# SPDX-License-Identifier: GPL-3.0-or-later
"""Grounding: a unified-planning contingent problem as a problem of the native core.

The package grounds problems itself because it keeps the actions whose preconditions are hidden static facts.
"""

from collections import defaultdict
from collections.abc import Iterable, Iterator, Mapping, Sequence
from dataclasses import dataclass
from itertools import chain, product
from typing import NamedTuple

from unified_planning.model import Fluent, FNode, InstantaneousAction, OperatorKind, Problem, ProblemKind, Type
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.model.problem_kind_versioning import LATEST_PROBLEM_KIND_VERSION
from unified_planning.model.walkers import ExpressionQuantifiersRemover
from unified_planning.plans import ActionInstance

from up_cpor import _core
from up_cpor._core import Literal, UnsupportedProblem

SUPPORTED_KIND = ProblemKind(
    {
        "ACTION_BASED",
        "CONTINGENT",
        "FLAT_TYPING",
        "HIERARCHICAL_TYPING",
        "NEGATIVE_CONDITIONS",
        "DISJUNCTIVE_CONDITIONS",
        "EQUALITIES",
        "EXISTENTIAL_CONDITIONS",
        "UNIVERSAL_CONDITIONS",
        "CONDITIONAL_EFFECTS",
        "FORALL_EFFECTS",
        "STATIC_FLUENTS_IN_BOOLEAN_ASSIGNMENTS",
        "FLUENTS_IN_BOOLEAN_ASSIGNMENTS",
        "UNDEFINED_INITIAL_SYMBOLIC",
    },
    version=LATEST_PROBLEM_KIND_VERSION,
)
"""The features of the problems that can be grounded."""


@dataclass(frozen=True)
class GroundProblem:
    """A problem of the core, and what its facts and actions are in the problem it was made from."""

    core: _core.Problem
    fluents: Sequence[FNode]
    """The fluent expression of every fact."""
    actions: Sequence[ActionInstance]
    """The instance of the original action for every action."""
    facts: Mapping[FNode, int]
    """The inverse of `fluents`."""


def ground(problem: Problem, deadline: _core.Deadline) -> GroundProblem:
    """Grounds `problem`. The models of the result's initial condition are the initial states of `problem`.

    The facts are the atoms that an action can change or that are not known initially. Facts and actions are numbered in
    the order in which fluents, actions and objects were declared. An action is left out if its precondition is false
    because of the other atoms, or if it observes one of them.

    Raises UnsupportedProblem, naming the feature, for a problem that the core cannot represent exactly, and Interrupted
    when the deadline has passed.
    """
    features = problem.kind.features - SUPPORTED_KIND.features
    if features:
        raise UnsupportedProblem(f"unsupported features: {', '.join(sorted(features))}")
    return _Grounder(problem, deadline).ground()


Row = tuple[int, ...]
"""Arguments of a fluent, as positions in the problem's list of objects."""

Binding = dict[FNode, int]
"""The objects that parameters and variables stand for."""

_TRUE = [_core.conjunction_token(0)]
_FALSE = [_core.disjunction_token(0)]


class _Relation:
    """A set of rows that can be searched by any of its columns."""

    def __init__(self, rows: Iterable[Row]):
        self.rows = list(rows)
        self._indexes: dict[tuple[int, ...], dict[Row, list[Row]]] = {}

    def by(self, columns: tuple[int, ...]) -> dict[Row, list[Row]]:
        """The rows, grouped by their values in `columns`."""
        if columns not in self._indexes:
            groups = defaultdict(list)
            for row in self.rows:
                groups[tuple([row[column] for column in columns])].append(row)
            self._indexes[columns] = dict(groups)
        return self._indexes[columns]

    def matches(self, columns: tuple[int, ...]) -> float:
        """The average number of rows that share their values in `columns`."""
        return len(self.rows) / max(1, len(self.by(columns)))


class _Operator(NamedTuple):
    """An operator of a formula in postfix notation whose operands are being written."""

    conjunction: bool
    operands: int
    start: int
    """The position of the first token of its first operand."""

    def write(self, tokens: list[int], values: list[bool | None]) -> None:
        """Completes the operator after its operands, the last ones in `values`, and replaces them there by its value.

        The value of a formula is None if it depends on facts. Only such formulas have tokens.
        """
        first = len(values) - self.operands
        depending = values[first:].count(None)
        value = None
        if (not self.conjunction) in values[first:]:
            value = not self.conjunction
            del tokens[self.start :]
        elif depending == 0:
            value = self.conjunction
        elif depending > 1:
            tokens.append((_core.conjunction_token if self.conjunction else _core.disjunction_token)(depending))
        values[first:] = [value]


class _Grounder:
    def __init__(self, problem: Problem, deadline: _core.Deadline):
        self._problem = problem
        self._deadline = deadline
        self._actions = list(problem.instantaneous_actions)
        self._ors = problem.or_constraints if isinstance(problem, ContingentProblem) else []
        self._oneofs = problem.oneof_constraints if isinstance(problem, ContingentProblem) else []
        self._manager = problem.environment.expression_manager
        self._objects = [self._manager.ObjectExp(o) for o in problem.all_objects]
        self._numbers = {o: number for number, o in enumerate(self._objects)}
        self._types: dict[Type, _Relation] = {}

        self._hidden = self._hidden_atoms()
        self._true = self._true_atoms()
        changing = {effect.fluent.fluent() for action in self._actions for effect in action.effects}
        # For every fluent that no action changes, the atoms that may be true.
        self._possible = {
            fluent: _Relation(self._hidden[fluent] | self._true[fluent])
            for fluent in problem.fluents
            if fluent not in changing
        }
        self._fluents: list[FNode] = []
        self._facts: dict[Fluent, dict[Row, int]] = {}
        for fluent in problem.fluents:
            rows = self._rows(fluent) if fluent in changing else sorted(self._hidden[fluent])
            self._facts[fluent] = {row: fact for fact, row in enumerate(rows, start=len(self._fluents))}
            self._fluents.extend(self._expression(fluent, row) for row in self._facts[fluent])

    def ground(self) -> GroundProblem:
        core = _core.Problem([str(fluent) for fluent in self._fluents])
        self._add_initial_condition(core)
        actions = list(self._add_actions(core))
        core.set_goal(self._formula([(goal, True) for goal in self._problem.goals], {}))
        return GroundProblem(core, self._fluents, actions, {fluent: fact for fact, fluent in enumerate(self._fluents)})

    def _add_initial_condition(self, core: _core.Problem) -> None:
        for fluent, facts in self._facts.items():
            for row, fact in facts.items():
                if row not in self._hidden[fluent]:
                    core.set_known(Literal(fact, row in self._true[fluent]))
        for members in self._ors:
            core.add_constraint(self._formula([(self._manager.Or(members), True)], {}))
        for members in self._oneofs:
            literals = []
            for member in members:
                atom = _atom(member, "a member of a oneof constraint")
                literals.append(Literal(self._facts[atom.fluent()][self._row(atom, {})], not member.is_not()))
            core.add_oneof(literals)

    def _add_actions(self, core: _core.Problem) -> Iterator[ActionInstance]:
        """Adds the actions to `core` and yields the instance of each."""
        for action in self._actions:
            observed = _observed_atom(action) if isinstance(action, SensingAction) else None
            parameters = [self._manager.ParameterExp(parameter) for parameter in action.parameters]
            for binding in self._bindings(parameters, action.preconditions, {}):
                precondition = self._formula([(p, True) for p in action.preconditions], binding)
                if precondition == _FALSE:
                    continue
                instance = ActionInstance(action, [self._objects[binding[p]] for p in parameters])
                if observed is None:
                    core.add_action(str(instance), precondition, list(self._effects(action, binding)))
                else:
                    fact = self._facts[observed.fluent()].get(self._row(observed, binding))
                    if fact is None:
                        continue
                    core.add_sensing_action(str(instance), precondition, fact)
                yield instance

    def _effects(self, action: InstantaneousAction, binding: Binding) -> Iterator[tuple[list[int], Literal]]:
        for effect in action.effects:
            variables = [self._manager.VariableExp(variable) for variable in effect.forall]
            for extended in self._bindings(variables, [effect.condition], binding):
                fact = self._facts[effect.fluent.fluent()][self._row(effect.fluent, extended)]
                for value in (True, False):
                    condition = self._formula([(effect.condition, True), (effect.value, value)], extended)
                    if condition != _FALSE:
                        yield condition, Literal(fact, value)

    def _hidden_atoms(self) -> dict[Fluent, set[Row]]:
        """The atoms that occur in a constraint on the initial state."""
        remover = ExpressionQuantifiersRemover(self._problem.environment)
        extractor = self._problem.environment.free_vars_extractor
        hidden: dict[Fluent, set[Row]] = {fluent: set() for fluent in self._problem.fluents}
        for members in chain(self._ors, self._oneofs):
            for member in members:
                for atom in extractor.get(remover.remove_quantifiers(member, self._problem)):
                    hidden[atom.fluent()].add(self._row(atom, {}))
        return hidden

    def _true_atoms(self) -> dict[Fluent, set[Row]]:
        """The atoms that are true in every initial state. All others that are not hidden are false in every one."""
        explicit: dict[Fluent, dict[Row, FNode]] = {fluent: {} for fluent in self._problem.fluents}
        for atom, value in self._problem.explicit_initial_values.items():
            explicit[atom.fluent()][self._row(atom, {})] = value
        true: dict[Fluent, set[Row]] = {fluent: set() for fluent in self._problem.fluents}
        for fluent, values in explicit.items():
            default = self._problem.fluents_defaults.get(fluent)
            for row in values if default is not None and default.is_false() else self._rows(fluent):
                initial = values.get(row, default)
                if row in self._hidden[fluent]:
                    continue
                if initial is None or not initial.is_bool_constant():
                    raise UnsupportedProblem(f"{self._expression(fluent, row)} has no initial value")
                if initial.is_true():
                    true[fluent].add(row)
        return true

    def _expression(self, fluent: Fluent, row: Row) -> FNode:
        return self._manager.FluentExp(fluent, [self._objects[number] for number in row])

    def _row(self, atom: FNode, binding: Binding) -> Row:
        return tuple([self._object(term, binding) for term in atom.args])

    def _object(self, term: FNode, binding: Binding) -> int:
        number = binding.get(term)
        if number is None:
            number = self._numbers.get(term)
        if number is None:
            raise UnsupportedProblem(f"{term} is used as an object of the problem")
        return number

    def _objects_of(self, object_type: Type) -> _Relation:
        """The objects of a type, as rows with one column."""
        if object_type not in self._types:
            objects = [self._manager.ObjectExp(o) for o in self._problem.objects(object_type)]
            self._types[object_type] = _Relation([(self._numbers[o],) for o in objects])
        return self._types[object_type]

    def _rows(self, fluent: Fluent) -> Iterator[Row]:
        """The arguments of every atom of `fluent`, in ascending order."""
        for row in product(*([o for (o,) in self._objects_of(p.type).rows] for p in fluent.signature)):
            self._deadline.check()
            yield row

    def _bindings(self, variables: Sequence[FNode], conditions: Iterable[FNode], binding: Binding) -> list[Binding]:
        """The extensions of `binding` to `variables`, in the order of the objects.

        Leaves out extensions under which one of `conditions` is false because of an atom that is false in every initial
        state and never changes. The work is proportional to the matches of such atoms, not to the number of extensions.
        """
        relations: list[tuple[Sequence[FNode], _Relation]] = [((v,), self._objects_of(v.type)) for v in variables]
        conjuncts = list(conditions)
        while conjuncts:
            conjunct = conjuncts.pop()
            if conjunct.is_and():
                conjuncts.extend(conjunct.args)
            elif conjunct.is_fluent_exp() and conjunct.fluent() in self._possible:
                relations.append((conjunct.args, self._possible[conjunct.fluent()]))

        # A join, always with the relation that multiplies the bindings least.
        free = set(variables)
        bindings = [binding]
        while relations:
            fixed = [tuple([i for i, term in enumerate(terms) if term not in free]) for terms, _ in relations]
            best = min(range(len(relations)), key=lambda r: relations[r][1].matches(fixed[r]))
            terms, relation = relations.pop(best)
            free.difference_update(terms)
            groups = relation.by(fixed[best])
            extended = []
            for old in bindings:
                self._deadline.check()
                for row in groups.get(tuple([self._object(terms[i], old) for i in fixed[best]]), ()):
                    new = old | dict(zip(terms, row, strict=True))
                    if [new[term] for term in terms] == [*row]:  # false if a repeated term got two values
                        extended.append(new)
            bindings = extended
        return sorted(bindings, key=lambda b: [b[variable] for variable in variables])

    def _formula(self, conjuncts: Iterable[tuple[FNode, bool]], binding: Binding) -> list[int]:
        """The formula, in postfix notation, that says that every expression has the value paired with it.

        Atoms that are not facts are replaced by their values, and constants are simplified away.
        """
        tokens: list[int] = []
        values: list[bool | None] = []
        todo: list[_Operator | tuple[FNode, bool, Binding]] = []

        def begin(conjunction: bool, operands: list[tuple[FNode, bool, Binding]]) -> None:
            todo.append(_Operator(conjunction, len(operands), len(tokens)))
            todo.extend(operands)

        begin(True, [(expression, value, binding) for expression, value in conjuncts])
        while todo:
            self._deadline.check()
            item = todo.pop()
            if isinstance(item, _Operator):
                item.write(tokens, values)
                continue
            expression, value, binding = item
            match expression.node_type:
                case OperatorKind.FLUENT_EXP:
                    row = self._row(expression, binding)
                    fact = self._facts[expression.fluent()].get(row)
                    if fact is None:
                        values.append((row in self._true[expression.fluent()]) == value)
                    else:
                        tokens.append(Literal(fact, value).code)
                        values.append(None)
                case OperatorKind.AND | OperatorKind.OR:
                    begin(expression.is_and() == value, [(arg, value, binding) for arg in expression.args])
                case OperatorKind.NOT:
                    todo.append((expression.arg(0), not value, binding))
                case OperatorKind.IMPLIES:
                    premise, conclusion = expression.args
                    begin(not value, [(premise, not value, binding), (conclusion, value, binding)])
                case OperatorKind.IFF:
                    left, right = expression.args
                    implications = [self._manager.Implies(left, right), self._manager.Implies(right, left)]
                    begin(value, [(implication, value, binding) for implication in implications])
                case OperatorKind.EXISTS | OperatorKind.FORALL:
                    body = expression.arg(0)
                    variables = [self._manager.VariableExp(variable) for variable in expression.variables()]
                    instances = self._bindings(variables, [body] if expression.is_exists() else [], binding)
                    begin(expression.is_forall() == value, [(body, value, instance) for instance in instances])
                case OperatorKind.EQUALS:
                    objects = {self._object(term, binding) for term in expression.args}
                    values.append((len(objects) == 1) == value)
                case OperatorKind.BOOL_CONSTANT:
                    values.append(expression.is_true() == value)
                case operator:
                    raise UnsupportedProblem(f"the operator {operator.name} in {expression}")
        return tokens or (_TRUE if values == [True] else _FALSE)


def _atom(literal: FNode, role: str) -> FNode:
    """The fluent expression that `literal` is or negates; `role` says what the literal is used as."""
    atom = literal.arg(0) if literal.is_not() else literal
    if not atom.is_fluent_exp():
        raise UnsupportedProblem(f"{role} is neither a fluent nor its negation: {literal}")
    return atom


def _observed_atom(action: SensingAction) -> FNode:
    if len(action.observed_fluents) != 1:
        raise UnsupportedProblem(
            f"sensing action {action.name} observes {len(action.observed_fluents)} fluents, not one"
        )
    if action.effects:
        raise UnsupportedProblem(f"sensing action {action.name} has effects")
    return _atom(action.observed_fluents[0], f"the observation of sensing action {action.name}")
