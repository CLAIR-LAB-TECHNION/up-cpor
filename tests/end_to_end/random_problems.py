# SPDX-License-Identifier: GPL-3.0-or-later
"""Random problems: tiny ones of any kind, and others that are too large to explore but have a solution."""

import random
from collections import OrderedDict
from collections.abc import Callable
from itertools import product
from typing import Any

from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.shortcuts import (
    FALSE,
    TRUE,
    And,
    Equals,
    Exists,
    Fluent,
    Forall,
    Iff,
    Implies,
    InstantaneousAction,
    Not,
    Object,
    Or,
    UserType,
    Variable,
)

PLACE = UserType("place")
ROOM = UserType("room", PLACE)
CELLAR = UserType("cellar", ROOM)
ATTIC = UserType("attic", PLACE)  # there is none
OBJECT = UserType("object")  # that of everything in PDDL without types

CONNECTIVES: list[Callable[..., FNode]] = [And, Or, Implies, Iff]

# How actions name a hidden fact: by their parameters, and by the arguments that the fluent has, given a room and these.
SIGNATURES: list[tuple[str, Callable[..., list[Any]]]] = [
    *[("x", lambda _, x: [x])] * 5,
    ("xy", lambda _, x, y: [x, y]),
    ("xy", lambda _, x, y: [y, x]),
    ("x", lambda _, x: [x, x]),
    ("x", lambda room, x: [x, room]),
    ("x", lambda room, x: [room, x]),
]


def tiny_problem(rng: random.Random) -> ContingentProblem:
    """A problem with three hidden facts, whose conditions are any formulas. It may have dead ends or no solution.

    An agent has to deal with three rooms. There is an action for the case that a condition holds and one for the case
    that it does not. Other actions can change everything, also in a way that does harm.
    """
    problem = ContingentProblem("tiny")
    rooms = [Object(f"room{number}", ROOM) for number in range(3)]
    problem.add_objects(rooms)
    parameters, arguments = rng.choice(SIGNATURES)
    room = rng.choice(rooms)
    arity = len(arguments(room, *parameters))
    fixed, done, lit = Fluent("fixed", x=ROOM), Fluent("done", x=ROOM), Fluent("lit")
    hidden = Fluent("hidden", _signature=OrderedDict.fromkeys("xy"[:arity], ROOM))
    for fluent in (fixed, hidden, done, lit):
        problem.add_fluent(fluent, default_initial_value=False)
    known = [hidden(*places) for places in product(rooms, repeat=arity)]  # except for three
    for fact in (*map(fixed, rooms), *known, done(rng.choice(rooms)), lit()):
        problem.set_initial_value(fact, rng.random() < 0.7)
    x, y = InstantaneousAction("", x=ROOM).parameter("x"), Variable("y", ROOM)

    def about(first: Any, second: Any = None) -> FNode:
        """What `hidden` says of the first room and, if there are two parameters, of the second one."""
        return hidden(*arguments(room, *[first, second or rng.choice([first, *rooms])][: len(parameters)]))

    unknown = [*map(about, rooms)]

    def any_atom(terms: list[Any]) -> FNode:
        fluent = rng.choice([fixed, fixed, hidden, done])
        return fluent(*rng.choices(terms, k=fluent.arity))

    def unknown_atom(terms: list[Any]) -> FNode:
        """One of the hidden facts, about one of the terms if that is possible."""
        return about(rng.choice(terms)) if len(parameters) == 1 else rng.choice(unknown)

    def formula(terms: list[Any], make_atom: Callable[[list[Any]], FNode] = any_atom, size: int = 0) -> FNode:
        """A formula of `size` parts, by default of up to five, about the terms."""
        size = size or rng.randint(1, 5)
        if size == 1:
            atom = make_atom(terms)
            return rng.choice([atom, atom, atom, Equals(rng.choice(terms), rng.choice(terms))])
        kind = rng.randrange(3)
        if kind == 0:
            return Not(formula(terms, make_atom, size - 1))
        if kind == 1:
            variable = Variable(f"v{size}", ROOM)
            return rng.choice([Exists, Forall])(formula([*terms, variable], make_atom, size - 1), variable)
        left = rng.randrange(1, size)
        return rng.choice(CONNECTIVES)(formula(terms, make_atom, left), formula(terms, make_atom, size - left))

    def add_action(name: str, precondition: FNode, facts: list[FNode]) -> InstantaneousAction:
        """Adds an action that changes some of the facts, those about y for every room."""
        action = InstantaneousAction(name, x=ROOM)
        action.add_precondition(precondition)
        for fact in facts:
            variables = [y] if any(term.is_variable_exp() for term in fact.args) else []
            value, condition = (formula([x, *variables, *rooms]) for _ in range(2))
            action.add_effect(fact, rng.choice([TRUE(), FALSE(), value]), rng.choice([TRUE(), condition]), variables)
        problem.add_action(action)
        return action

    for fact, task in zip(unknown, map(done, rooms), strict=True):
        problem.add_unknown_initial_constraint(fact)
        problem.add_goal(rng.choice([task, task, Or(task, formula(rooms))]))
    if rng.random() < 0.5:
        problem.add_oneof_initial_constraint([rng.choice([fact, Not(fact)]) for fact in unknown])
    if rng.random() < 0.5:
        problem.add_or_initial_constraint([formula(rooms, unknown_atom), formula(rooms, unknown_atom)])
    for number in range(rng.randint(1, 2)):
        look = SensingAction(f"look{number}", OrderedDict((parameter, ROOM) for parameter in parameters))
        observed = rng.choice([about(*look.parameters), about(*look.parameters), done(x)])
        look.add_observed_fluent(rng.choice([observed, Not(observed)]))
        look.add_precondition(rng.choice([TRUE(), formula([*look.parameters, *rooms])]))
        problem.add_action(look)
    condition = formula([x, *rooms], unknown_atom)
    for name, case in (("do", condition), ("do_otherwise", Not(condition))):
        add_action(name, case, rng.choice([[], [], [about(x)], [lit()]])).add_effect(done(x), True)
    for number in range(rng.randint(1, 2)):
        facts = rng.sample([done(x), about(x), lit(), rng.choice([done(y), about(y)])], rng.randint(1, 2))
        add_action(f"act{number}", rng.choice([TRUE(), formula([x, *rooms])]), facts)
    return problem


def solvable_problem(seed: int) -> ContingentProblem:
    """A problem that has a solution and no dead ends, whatever the seed.

    An agent has to do tasks in a few rooms, and 8 to 10 facts are hidden from it. It can walk everywhere and back,
    find out every hidden fact again and again, and restore the charge that some tasks use up; this changes no hidden
    fact. A fact is found out by observing it or a lamp that the agent lets show it. Every task can be done for every
    combination of the hidden facts. So there is always a way: find out everything, do the tasks one by one, which may
    change hidden facts in a way that is then known, and at last do what else the goal asks for.

    A few problems have no sensing actions. Their tasks can be done without knowing anything.
    """
    return _Generator(random.Random(seed)).problem


class _Generator:
    def __init__(self, rng: random.Random):
        self._rng = rng
        self.problem = ContingentProblem("random")
        typed = rng.random() < 0.7
        self._place, self._room, self._cellar, self._attic = (PLACE, ROOM, CELLAR, ATTIC) if typed else (OBJECT,) * 4
        types = [self._cellar, *rng.choices([self._room, self._cellar], k=rng.randint(1, 4))]
        self._rooms = [Object(f"room{number}", type_) for number, type_ in enumerate(types)]
        self.problem.add_objects(self._rooms)
        # In PDDL, a type has to be that of something else than a variable.
        self.problem.add_fluent("above", x=self._attic, y=self._cellar, default_initial_value=False)
        self._at, self._charged, self._lit = Fluent("at", x=self._place), Fluent("charged"), Fluent("lit")
        self._can_sense = rng.random() < 0.95
        self._can_change = rng.random() < 0.7  # hidden facts
        self._has_formulas = rng.random() < 0.7  # else the conditions are conjunctions of literals, except in effects
        self._hidden: list[FNode] = []
        self._goals: list[FNode] = []
        self._add_moves()
        while len(self._hidden) < 8:
            self._add_hidden_fluent()
        self._constrain()
        self._add_tasks()
        self._add_goals()

    def _some(self, *weights: int) -> int:
        """A number from 0 on that is chosen in proportion to its weight."""
        return self._rng.choices(range(len(weights)), weights)[0]

    def _said(self, fact: FNode) -> FNode:
        """The fact, or a formula with a quantifier that says the same."""
        if not fact.args or not self._has_formulas or self._rng.random() < 0.7:
            return fact
        z = Variable("z", self._place)
        room, holds = self._about(fact, z)
        same = Equals(z, room)
        return self._rng.choice([Exists(And(same, holds), z), Forall(Implies(same, holds), z)])

    def _about(self, fact: FNode, place: Any) -> tuple[FNode, FNode]:
        """One of the arguments of the fact, and the fact with `place` instead of it."""
        chosen = self._rng.randrange(len(fact.args))
        arguments = [place if number == chosen else argument for number, argument in enumerate(fact.args)]
        return fact.arg(chosen), fact.fluent()(*arguments)

    def _formula(self, statements: list[FNode]) -> FNode:
        """A formula that consists of the statements, in this order. Some of them and of its other parts are negated."""
        if len(statements) == 1:
            formula = statements[0]
        else:
            cut = self._rng.randrange(1, len(statements))
            formula = self._rng.choice(CONNECTIVES)(self._formula(statements[:cut]), self._formula(statements[cut:]))
        return self._rng.choice([formula, Not(formula)])

    def _anything(self) -> FNode:
        """A formula about hidden facts and others that actions change."""
        if self._rng.random() < 0.3:
            x = Variable("x", self._rng.choice([self._place, self._room, self._cellar, self._attic]))
            y = Variable("y", self._place)
            first, second = self._rng.choices(self._hidden, k=2)
            statements = [self._about(first, x)[1], Equals(x, y), self._about(second, y)[1]]
            inner, outer = self._rng.choices([Exists, Forall], k=2)
            return outer(inner(self._formula(statements), y), x)
        facts = [*self._hidden, self._charged(), self._lit(), self._at(self._rng.choice(self._rooms))]
        return self._formula([self._said(fact) for fact in self._rng.choices(facts, k=self._rng.randint(1, 4))])

    def _weakened(self, condition: FNode) -> FNode:
        """The condition or one that follows from it."""
        return Or(condition, self._anything()) if self._has_formulas and self._rng.random() < 0.1 else condition

    def _add_moves(self) -> None:
        """Adds actions that change no hidden fact: to walk between the rooms, to charge and to discharge."""
        rng = self._rng
        self.problem.add_fluent(self._at, default_initial_value=False)
        self.problem.set_initial_value(self._at(rng.choice(self._rooms)), True)
        for fluent in (self._charged, self._lit):
            self.problem.add_fluent(fluent, default_initial_value=rng.random() < 0.5)
        has_doors = rng.random() < 0.5  # or walls where there are none
        border = Fluent("door" if has_doors else "wall", x=self._place, y=self._place)
        self.problem.add_fluent(border, default_initial_value=not has_doors)
        for number, there in enumerate(self._rooms[1:], 1):
            here = rng.choice(self._rooms[:number])
            self.problem.set_initial_value(border(here, there), has_doors)
            self.problem.set_initial_value(border(there, here), has_doors)
        go = InstantaneousAction("go", x=self._room, y=self._room)
        go.add_precondition(self._at(go.x))
        go.add_precondition(border(go.x, go.y) if has_doors else Not(border(go.x, go.y)))
        go.add_effect(self._at(go.x), False)
        go.add_effect(self._at(go.y), True)
        self.problem.add_action(go)
        for name, value in (("charge", True), ("discharge", False)):
            action = InstantaneousAction(name)
            action.add_effect(self._charged, value)
            self.problem.add_action(action)
        for fluent in (self._charged, self._lit):
            self._add_sensing_action(f"read_{fluent.name}", "", fluent)

    def _add_sensing_action(self, name: str, parameters: str, fact_of: Callable[..., FNode]) -> None:
        """Adds an action that observes a fact. If this is about rooms, some have to be done in one of them."""
        if not self._can_sense:
            return
        action = SensingAction(name, OrderedDict((parameter, self._room) for parameter in parameters))
        observed = fact_of(*action.parameters)
        action.add_observed_fluent(self._rng.choice([observed, Not(observed)]))
        if action.parameters and self._rng.random() < 0.7:
            action.add_precondition(self._weakened(self._said(self._at(self._rng.choice(action.parameters)))))
        self.problem.add_action(action)

    def _add_hidden_fluent(self) -> None:
        """Adds a hidden fact for each room, a way to find it out, and for some an action that changes it. Each may also
        be about a second room."""
        rng = self._rng
        parameters, arguments = rng.choice(SIGNATURES)
        room = rng.choice(self._rooms)
        arity = len(arguments(room, *parameters))
        fluent = Fluent(f"hidden{len(self._hidden)}", _signature=OrderedDict.fromkeys("xy"[:arity], self._place))
        default = rng.choice([None, False, True] if arity == 1 else [False, True])
        self.problem.add_fluent(fluent, default_initial_value=default)

        def fact_of(*given: Any) -> FNode:
            return fluent(*arguments(room, *given))

        for first in self._rooms:
            fact = fact_of(*[first, rng.choice(self._rooms)][: len(parameters)])
            self._hidden.append(fact)
            if default is None or rng.random() < 0.9:  # else it is only hidden if another constraint is about it
                self.problem.add_unknown_initial_constraint(rng.choice([fact, Not(fact)]))
            if rng.random() < 0.2:  # which says nothing about a hidden fact
                self.problem.set_initial_value(fact, rng.random() < 0.5)
        if rng.random() < 0.7:
            self._add_sensing_action(f"look_{fluent.name}", parameters, fact_of)
        else:
            show = InstantaneousAction(f"show_{fluent.name}", OrderedDict((name, self._room) for name in parameters))
            show.add_precondition(self._weakened(self._said(self._at(show.x))))
            self._add_assignment(show, self._lit(), fact_of(*show.parameters))
            self.problem.add_action(show)
        change = InstantaneousAction(f"change_{fluent.name}", OrderedDict((name, self._room) for name in parameters))
        change.add_precondition(self._at(change.x))
        changed = fact_of(*change.parameters)
        is_changed = self._can_change and len(parameters) == 1  # with two of them, FF needs minutes for some problems
        kind = self._some(3, 1, 1, 1) if is_changed else 0
        if kind == 1:
            value = rng.random() < 0.5
            change.add_effect(changed, value)
            if rng.random() < 0.5:
                fact = rng.choice(self._hidden[-len(self._rooms) :])
                self._goals.append(self._said(fact) if value else Not(self._said(fact)))
        elif kind > 1:
            if rng.random() < 0.3:
                change.add_precondition(self._formula([changed, rng.choice(self._hidden)]))
            if kind == 2:
                self._add_assignment(change, changed, Not(changed))
            else:
                self._add_side_effects(change)
        if change.effects:
            self.problem.add_action(change)

    def _add_assignment(self, action: InstantaneousAction, fact: FNode, value: FNode) -> None:
        """Adds effects that give the value to the fact, in one of several ways. An effect that adds a fact wins over
        one that deletes it."""
        kind = self._some(1, 1, 1)
        if kind == 0:
            action.add_effect(fact, value)
        else:
            action.add_effect(fact, True, value)
            action.add_effect(fact, False, Not(value) if kind == 1 else TRUE())

    def _add_side_effects(self, action: InstantaneousAction) -> None:
        """Adds up to three effects on hidden facts. Some of them never happen."""
        rng = self._rng
        for _ in range(self._some(0, 3, 2, 1)):
            fact = rng.choice(self._hidden)
            variables = [Variable("v", rng.choice([self._room, self._cellar]))] if rng.random() < 0.3 else []
            place: Any = [*variables, *action.parameters, fact.arg(0)][0]
            first, second = (self._about(other, place)[1] for other in rng.choices(self._hidden, k=2))
            value = rng.choice([TRUE(), FALSE(), first, self._anything()])
            condition = rng.choice([TRUE(), And(first, Not(first)), self._formula([first, second]), self._anything()])
            action.add_effect(rng.choice([fact, self._about(fact, place)[1]]), value, condition, variables)

    def _constrain(self) -> None:
        """Constrains the initial values, all in accordance with one initial state."""
        rng = self._rng
        literals = [rng.choice([fact, Not(fact)]) for fact in self._hidden]  # that hold there
        for _ in range(self._some(3, 3, 3, 1)):
            first, *others = rng.sample(literals, self._some(0, 1, 4, 6, 6, 4, 0, 3))
            false = [Not(literal) for literal in others]
            if rng.random() < 0.2:
                false.append(rng.choice([*false, Not(first)]))
            self.problem.add_oneof_initial_constraint([*false, first])
        for _ in range(rng.randint(0, 4)):
            first, second, *others = rng.sample(literals, rng.randint(2, 4))
            holds = rng.choice([first, first, And(first, second), Iff(first, second), Implies(Not(first), second)])
            self.problem.add_or_initial_constraint([*(self._formula([other]) for other in others), holds])

    def _add_tasks(self) -> None:
        """Adds up to four tasks. Each has one action for each case, or one with conditional effects for all."""
        rng = self._rng
        for number in range(self._some(1, 3, 6, 10, 10)):
            done = Fluent(f"done{number}")
            self.problem.add_fluent(done, default_initial_value=False)
            self._goals.append(done())
            cases = self._cases()
            if not self._can_sense or rng.random() < 0.15:
                action = InstantaneousAction(f"do{number}")
                for case in cases:
                    action.add_effect(done, True, case)
                self.problem.add_action(action)
                continue
            for name, case in enumerate(cases):
                action = InstantaneousAction(f"do{number}_{name}")
                action.add_precondition(self._weakened(case))
                if rng.random() < 0.7:
                    action.add_precondition(self._at(rng.choice(self._rooms)))
                if rng.random() < 0.3:
                    action.add_precondition(self._charged)
                    self._add_assignment(action, self._charged(), self._anything())
                action.add_effect(done, True)
                if self._can_change and rng.random() < 0.3:
                    self._add_side_effects(action)
                self.problem.add_action(action)

    def _cases(self) -> list[FNode]:
        """Conditions on up to three hidden facts. Whatever the values are, at least one holds."""
        facts = self._rng.sample(self._hidden, self._some(0, 1, 2, 3))
        if self._has_formulas and self._rng.random() < 0.4:
            formula = self._formula([*facts, *self._rng.choices(facts, k=self._some(1, 1, 1, 1))])
            return [formula, Not(formula)]
        cases = self._terms(facts)
        if len(cases) > 2 and self._has_formulas and self._rng.random() < 0.2:
            cases[:2] = [Or(cases[:2])]
        return cases

    def _terms(self, facts: list[FNode]) -> list[FNode]:
        """Conjunctions of literals over `facts`, of which exactly one holds whatever the values are."""
        if not facts or self._rng.random() < 0.15:
            return [TRUE()]
        first, *others = facts
        return [And(literal, term) for literal in (self._said(first), Not(first)) for term in self._terms(others)]

    def _add_goals(self) -> None:
        """Adds the goals, among them some that can still be reached when the others are."""
        if self._rng.random() < 0.3:
            self._goals.append(Not(self._charged()))
        if self._rng.random() < 0.3:
            self._goals.append(self._said(self._at(self._rng.choice(self._rooms))))
        for goal in self._goals:
            self.problem.add_goal(self._weakened(goal))
