# SPDX-License-Identifier: GPL-3.0-or-later
"""Grounding: a unified-planning contingent problem as a problem of the native core.

The package grounds problems itself because it keeps the actions whose preconditions are hidden static facts.
"""

from collections import Counter, defaultdict
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from functools import cached_property
from itertools import chain, product
from typing import NamedTuple

from unified_planning.exceptions import UPUsageError
from unified_planning.model import (
    AbstractProblem,
    Action,
    FNode,
    InstantaneousAction,
    OperatorKind,
    Problem,
    ProblemKind,
    Type,
)
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.model.problem_kind_versioning import LATEST_PROBLEM_KIND_VERSION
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
    """A problem of the core, the problem it was made from, and what its facts and actions are there."""

    original: Problem
    core: _core.Problem
    fluents: Sequence[FNode]
    """The fluent expression of every fact."""
    actions: Sequence[ActionInstance]
    """The instance of the original action for every action."""
    facts: Mapping[FNode, int]
    """The inverse of `fluents`."""

    @cached_property
    def _numbers(self) -> dict[tuple[Action, tuple[FNode, ...]], int]:
        return {(a.action, a.actual_parameters): number for number, a in enumerate(self.actions)}

    def number_of(self, action: ActionInstance) -> int | None:
        """The number of an action, or nothing if the ground problem does not have it."""
        return self._numbers.get((action.action, action.actual_parameters))


def ground(
    problem: AbstractProblem, deadline: _core.Deadline | None = None, *, keep_known_observations: bool = False
) -> GroundProblem:
    """Grounds `problem`. The models of the result's initial condition are the initial states of `problem`.

    The facts are the atoms that an action writes or that are not known initially. Facts and actions are numbered in the
    order in which fluents, actions and objects were declared. An action is left out if its precondition is false
    because of the other atoms. An action that observes one of them tells nothing; it is left out too, unless
    `keep_known_observations` asks for it, which makes a fact of the atom.

    Raises UnsupportedProblem, naming the feature, for a problem that the core cannot represent exactly, and Interrupted
    when the deadline has passed.
    """
    features = problem.kind.features - SUPPORTED_KIND.features
    if features:
        raise UnsupportedProblem(f"unsupported features: {', '.join(sorted(features))}")
    assert isinstance(problem, Problem)
    return _Grounder(problem, deadline or _core.Run().deadline, keep_known_observations).ground()


Atom = tuple[int, ...]
"""The positions of a fluent and of its arguments in the problem's lists of fluents and objects."""

Binding = dict[FNode, int]
"""The positions of the objects that parameters and variables stand for."""

Token = int | tuple[Atom | int, bool]
"""An operator of the core's postfix notation, or a literal: the value of an atom, or of the formula that the token with
the given number completed."""

_TRUE: list[Token] = [_core.conjunction_token(0)]
_FALSE: list[Token] = [_core.disjunction_token(0)]


class _Relation:
    """A set of rows of objects that can be searched by any of its columns."""

    def __init__(self, rows: list[tuple[int, ...]]):
        self.rows = rows
        self._indexes: dict[tuple[int, ...], dict[tuple[int, ...], list[tuple[int, ...]]]] = {}

    def by(self, columns: tuple[int, ...]) -> dict[tuple[int, ...], list[tuple[int, ...]]]:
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


class _Effect(NamedTuple):
    """Gives `atom` a value where `condition` holds, for all objects that `variables` can stand for."""

    variables: list[FNode]
    condition: FNode
    atom: FNode
    value: bool


class _Schema(NamedTuple):
    """An action whose parameters are not bound yet."""

    action: InstantaneousAction
    parameters: list[FNode]
    precondition: FNode
    effects: list[_Effect]
    observed: FNode | None


class _Instance(NamedTuple):
    """An action whose parameters are bound."""

    schema: _Schema
    binding: Binding
    precondition: list[Token]
    effects: list[tuple[list[Token], Atom, bool]]
    observed: Atom | None

    def reads(self) -> set[Atom]:
        """The atoms that it observes or that occur in its conditions."""
        conditions = [self.precondition, *[condition for condition, _, _ in self.effects]]
        names = {token[0] for condition in conditions for token in condition if isinstance(token, tuple)}
        return {name for name in (*names, self.observed) if isinstance(name, tuple)}

    def writes(self) -> set[Atom]:
        return {atom for _, atom, _ in self.effects}


@dataclass(frozen=True, eq=False)
class _Scope:
    """The binding of a formula or of one instance of a quantifier's body. A scope is equal only to itself."""

    binding: Binding


class _Part(NamedTuple):
    """The statement that an expression has a value."""

    expression: FNode
    value: bool
    scope: _Scope


class _Operator(NamedTuple):
    """A conjunction or disjunction that says the same as `part` and waits for its operands."""

    conjunction: bool
    operands: int
    part: _Part


class _Grounder:
    def __init__(self, problem: Problem, deadline: _core.Deadline, keep_known_observations: bool):
        self._problem = problem
        self._deadline = deadline
        self._keep_known_observations = keep_known_observations
        self._ors = problem.or_constraints if isinstance(problem, ContingentProblem) else []
        self._oneofs = problem.oneof_constraints if isinstance(problem, ContingentProblem) else []
        self._manager = problem.environment.expression_manager
        self._fluents = {fluent: number for number, fluent in enumerate(problem.fluents)}
        self._objects = [self._manager.ObjectExp(o) for o in problem.all_objects]
        self._numbers = {o: number for number, o in enumerate(self._objects)}
        self._types: dict[Type, _Relation] = {}
        self._schemas = [self._schema(action) for action in problem.instantaneous_actions]

        self._hidden = self._hidden_atoms()
        self._true = self._true_atoms()
        # For the number of every fluent that no action changes, the arguments with which it may be true.
        changing = {effect.atom.fluent() for schema in self._schemas for effect in schema.effects}
        rows = defaultdict(list)
        for number, *row in self._hidden | self._true:
            deadline.check()
            rows[number].append(tuple(row))
        self._possible = {n: _Relation(rows[n]) for fluent, n in self._fluents.items() if fluent not in changing}
        self._written: set[Atom] | None = None  # by the instances of the actions, once these are known

    def ground(self) -> GroundProblem:
        instances, written = self._instances()
        atoms = sorted(self._hidden | written | {i.observed for i in instances if i.observed is not None})
        facts: dict[Atom, int] = {atom: fact for fact, atom in enumerate(atoms)}

        def encode(tokens: list[Token]) -> list[int]:
            codes = []
            for token in tokens:
                if isinstance(token, tuple):
                    name, value = token
                    token = Literal(len(facts) + name if isinstance(name, int) else facts[name], value).code
                codes.append(token)
            return codes

        fluents = [self._expression(atom) for atom in atoms]
        core = _core.Problem([str(fluent) for fluent in fluents])
        for atom, fact in facts.items():
            if atom not in self._hidden:
                core.set_known(Literal(fact, atom in self._true))
        for members in self._ors:
            core.add_constraint(encode(self._formula(self._manager.Or(members), {})))
        for members in self._oneofs:
            literals = []
            for member in members:
                atom = self._atom(_atom_of(member, "a member of a oneof constraint"), {})
                literals.append(Literal(facts[atom], not member.is_not()))
            core.add_oneof(literals)
        actions = []
        for schema, binding, precondition, effects, observed in instances:
            self._deadline.check()
            action = ActionInstance(schema.action, [self._objects[binding[p]] for p in schema.parameters])
            if observed is None:
                writes = [(encode(condition), Literal(facts[atom], value)) for condition, atom, value in effects]
                core.add_action(str(action), encode(precondition), writes)
            else:
                core.add_sensing_action(str(action), encode(precondition), facts[observed])
            actions.append(action)
        core.set_goal(encode(self._formula(self._manager.And(self._problem.goals), {})))
        return GroundProblem(
            self._problem, core, fluents, actions, {fluent: fact for fact, fluent in enumerate(fluents)}
        )

    def _instances(self) -> tuple[list[_Instance], set[Atom]]:
        """The instances of the actions and the atoms that they write."""
        every = (
            self._instance(schema, binding)
            for schema in self._schemas
            for binding in self._bindings(schema.parameters, schema.precondition, {})
        )
        instances = dict(enumerate(filter(None, every)))
        writers = Counter(atom for instance in instances.values() for atom in instance.writes())
        self._written = set(writers)
        readers = defaultdict(set)
        for number, instance in instances.items():
            for atom in instance.reads():
                readers[atom].add(number)
        # An atom that turns out not to vary can make conditions false, so that even fewer atoms are written.
        outdated = {number for atom in readers if not self._varies(atom) for number in readers[atom]}
        while outdated:
            old = instances[number := outdated.pop()]
            new = self._instance(old.schema, old.binding)
            if new:
                instances[number] = new
            else:
                del instances[number]
            for atom in old.writes() - (new.writes() if new else set()):
                writers[atom] -= 1
                if not writers[atom]:
                    self._written.remove(atom)
                    if not self._varies(atom):
                        outdated |= readers[atom] & instances.keys()
        return list(instances.values()), self._written

    def _varies(self, atom: Atom) -> bool:
        """Whether the atom is a fact. Until the instances are known, every atom that an effect could write is one."""
        if self._written is None:
            return atom in self._hidden or atom[0] not in self._possible
        return atom in self._hidden or atom in self._written

    def _instance(self, schema: _Schema, binding: Binding) -> _Instance | None:
        """The instance, or nothing if it is left out."""
        precondition = self._formula(schema.precondition, binding)
        if precondition == _FALSE:
            return None
        observed = None if schema.observed is None else self._atom(schema.observed, binding)
        if observed is not None and not self._varies(observed) and not self._keep_known_observations:
            return None
        effects = []
        for effect in schema.effects:
            for extended in self._bindings(effect.variables, effect.condition, binding):
                condition = self._formula(effect.condition, extended)
                if condition != _FALSE:
                    effects.append((condition, self._atom(effect.atom, extended), effect.value))
        return _Instance(schema, binding, precondition, effects, observed)

    def _schema(self, action: InstantaneousAction) -> _Schema:
        """Has two effects for each effect of `action`, one for each value that it can give."""
        effects = []
        for effect in action.effects:
            variables = [self._manager.VariableExp(variable) for variable in effect.forall]
            for value, source in ((True, effect.value), (False, self._manager.Not(effect.value))):
                condition = self._manager.And(effect.condition, source)
                effects.append(_Effect(variables, condition, effect.fluent, value))
        parameters = [self._manager.ParameterExp(parameter) for parameter in action.parameters]
        observed = observed_atom(action) if isinstance(action, SensingAction) else None
        return _Schema(action, parameters, self._manager.And(action.preconditions), effects, observed)

    def _hidden_atoms(self) -> set[Atom]:
        """The atoms that occur in a constraint on the initial state. A quantifier without instances has none."""
        hidden: set[Atom] = set()
        seen: set[FNode] = set()
        todo = [*chain(*self._ors, *self._oneofs)]
        while todo:
            expression = todo.pop()
            if expression in seen:
                continue
            seen.add(expression)
            if expression.is_fluent_exp():
                variables = list({term for term in expression.args if term.is_variable_exp()})
                hidden.update(self._atom(expression, b) for b in self._bindings(variables, self._manager.TRUE(), {}))
            elif not (expression.is_exists() or expression.is_forall()) or all(
                self._objects_of(variable.type).rows for variable in expression.variables()
            ):
                todo.extend(expression.args)
        return hidden

    def _true_atoms(self) -> set[Atom]:
        """The atoms that are true in every initial state. All others that are not hidden are false in every one."""
        values: dict[Atom, FNode | None] = {}
        for fluent, number in self._fluents.items():
            default = self._problem.fluents_defaults.get(fluent)
            if default is None or not default.is_false():
                for row in product(*([o for (o,) in self._objects_of(p.type).rows] for p in fluent.signature)):
                    self._deadline.check()
                    values[number, *row] = default
        values.update((self._atom(e, {}), value) for e, value in self._problem.explicit_initial_values.items())
        true = set()
        for atom, value in values.items():
            self._deadline.check()
            if atom in self._hidden:
                continue
            if value is None or not value.is_bool_constant():
                raise UnsupportedProblem(f"{self._expression(atom)} has no constant initial value")
            if value.is_true():
                true.add(atom)
        return true

    def _expression(self, atom: Atom) -> FNode:
        return self._manager.FluentExp(self._problem.fluents[atom[0]], [self._objects[number] for number in atom[1:]])

    def _atom(self, expression: FNode, binding: Binding) -> Atom:
        return self._fluents[expression.fluent()], *[self._object(term, binding) for term in expression.args]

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
            if not object_type.is_user_type():
                raise UnsupportedProblem(f"a parameter or variable of the type {object_type}")
            objects = [self._manager.ObjectExp(o) for o in self._problem.objects(object_type)]
            self._types[object_type] = _Relation([(self._numbers[o],) for o in objects])
        return self._types[object_type]

    def _bindings(self, variables: Sequence[FNode], condition: FNode, binding: Binding) -> list[Binding]:
        """The extensions of `binding` to `variables`, in the order of the objects.

        Leaves out extensions under which `condition` is false because of an atom that is false in every initial state
        and whose fluent never changes. The work is proportional to the matches of such atoms, not to the number of
        extensions.
        """
        relations: list[tuple[Sequence[FNode], _Relation]] = [((v,), self._objects_of(v.type)) for v in variables]
        conjuncts = [condition]
        seen = set()  # a conjunction can be a part of many others
        while conjuncts:
            conjunct = conjuncts.pop()
            if conjunct in seen:
                continue
            seen.add(conjunct)
            if conjunct.is_and():
                conjuncts.extend(conjunct.args)
            elif conjunct.is_fluent_exp() and (number := self._fluents[conjunct.fluent()]) in self._possible:
                relations.append((conjunct.args, self._possible[number]))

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

        def position(extended: Binding) -> list[int]:
            self._deadline.check()
            return [extended[variable] for variable in variables]

        bindings.sort(key=position)
        return bindings

    def _formula(self, expression: FNode, binding: Binding) -> list[Token]:
        """The formula of `expression`, or _TRUE or _FALSE if the atoms that do not vary decide its value."""
        tokens: list[Token] = []
        values: list[bool | None] = []  # of the formulas that wait for their operator; None if varying atoms decide
        written: dict[_Part, tuple[int, bool | None]] = {}  # the token that completed a part, and its value
        todo: list[_Operator | _Part] = [_Part(expression, True, _Scope(binding))]
        while todo:
            self._deadline.check()
            item = todo.pop()
            if isinstance(item, _Operator):
                conjunction, count, part = item
                first = len(values) - count
                operands = values[first:]
                absorbing = not conjunction
                value = absorbing if absorbing in operands else None if None in operands else conjunction
                written[part] = len(tokens), value
                tokens.append((_core.conjunction_token if conjunction else _core.disjunction_token)(count))
                values[first:] = [value]
            elif item in written:
                token, value = written[item]
                tokens.append((token, True))
                values.append(value)
            else:
                expression, value, scope = item
                if expression.is_fluent_exp() and self._varies(atom := self._atom(expression, scope.binding)):
                    tokens.append((atom, value))
                    values.append(None)
                else:
                    conjunction, parts = self._operands(item)
                    todo.append(_Operator(conjunction, len(parts), item))
                    todo.extend(parts)
        [value] = values
        return tokens if value is None else _TRUE if value else _FALSE

    def _operands(self, part: _Part) -> tuple[bool, list[_Part]]:
        """The statements whose conjunction, if the first result is true, or else disjunction says the same as `part`.

        A constant has none. An atom in `part` must not vary.
        """
        expression, value, scope = part
        match expression.node_type:
            case OperatorKind.BOOL_CONSTANT:
                return expression.is_true() == value, []
            case OperatorKind.FLUENT_EXP:
                return (self._atom(expression, scope.binding) in self._true) == value, []
            case OperatorKind.EQUALS:
                objects = {self._object(term, scope.binding) for term in expression.args}
                return (len(objects) == 1) == value, []
            case OperatorKind.NOT:
                return True, [_Part(expression.arg(0), not value, scope)]
            case OperatorKind.AND | OperatorKind.OR:
                return expression.is_and() == value, [_Part(arg, value, scope) for arg in expression.args]
            case OperatorKind.IMPLIES:
                premise, conclusion = expression.args
                return not value, [_Part(premise, not value, scope), _Part(conclusion, value, scope)]
            case OperatorKind.IFF:
                left, right = expression.args
                implications = [self._manager.Implies(left, right), self._manager.Implies(right, left)]
                return value, [_Part(implication, value, scope) for implication in implications]
            case OperatorKind.EXISTS | OperatorKind.FORALL:
                body = expression.arg(0)
                # Also those that the body does not use: if there is no object for one, the quantifier has no instance.
                variables = [self._manager.VariableExp(variable) for variable in expression.variables()]
                condition = body if expression.is_exists() else self._manager.TRUE()
                bindings = self._bindings(variables, condition, scope.binding)
                return expression.is_forall() == value, [_Part(body, value, _Scope(binding)) for binding in bindings]
            case operator:
                raise UnsupportedProblem(f"the operator {operator.name} in {expression}")


def _atom_of(literal: FNode, role: str) -> FNode:
    """The fluent expression that `literal` is or negates; `role` says what the literal is used as."""
    atom = literal.arg(0) if literal.is_not() else literal
    if not atom.is_fluent_exp():
        raise UnsupportedProblem(f"{role} is neither a fluent nor its negation: {literal}")
    return atom


def observed_atom(action: SensingAction) -> FNode:
    """The fluent expression whose value the action reports, also if the action is declared to observe its negation.

    Raises UnsupportedProblem if it is not exactly one or if the action has effects.
    """
    # Deviation: SDR §2 also has actions that observe several fluents or have effects. They have to be split.
    count = len(action.observed_fluents)
    if count != 1 or action.effects:
        problem = "has effects" if count == 1 else f"observes {count} fluents, not one"
        raise UnsupportedProblem(f"sensing action {action.name} {problem}; docs/DECISIONS.md says how to split it")
    return _atom_of(action.observed_fluents[0], f"the observation of sensing action {action.name}")


def possible_values(action: ActionInstance) -> tuple[bool, bool] | tuple[None]:
    """The values that an action may observe, or None alone if it observes nothing."""
    return (False, True) if isinstance(action.action, SensingAction) else (None,)


def observation(action: ActionInstance, value: bool | None) -> dict[FNode, FNode]:
    """What unified-planning is told about an action that observed `value`: the observed fluent with its value, or
    nothing for None."""
    if value is None:
        return {}
    assert isinstance(action.action, SensingAction)
    manager = action.action.environment.expression_manager
    parameters = map(manager.ParameterExp, action.action.parameters)
    fluent = observed_atom(action.action).substitute(dict(zip(parameters, action.actual_parameters, strict=True)))
    return {fluent: manager.Bool(value)}


def observed_value(action: ActionInstance, reported: Mapping[FNode, FNode]) -> bool | None:
    """The value for which `observation` gives what was reported.

    Raises UPUsageError if there is none.
    """
    possible = {value: observation(action, value) for value in possible_values(action)}
    for value, expected in possible.items():
        if reported == expected:
            return value
    raise UPUsageError(f"{action} is answered by {' or '.join(map(str, possible.values()))}, not by {reported}")
