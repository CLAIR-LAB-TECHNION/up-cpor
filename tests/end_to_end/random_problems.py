# SPDX-License-Identifier: GPL-3.0-or-later
"""Random problems with so many hidden facts that their belief space cannot be explored."""

import random

from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.shortcuts import And, Fluent, InstantaneousAction, Not, Object, UserType

ROOM = UserType("room")
AT, DOOR, CHARGED = Fluent("at", x=ROOM), Fluent("door", x=ROOM, y=ROOM), Fluent("charged")


def solvable_problem(seed: int) -> ContingentProblem:
    """A problem that has a solution and no dead ends, whatever the seed.

    An agent has to do tasks in a few rooms, and 8 to 10 facts are hidden from it. It can walk everywhere and back,
    observe every hidden fact again and again, and restore the charge that some tasks use up. Every task can be done for
    every combination of the hidden facts that it depends on. So there is always a way: find out everything, then do the
    tasks one by one.
    """
    rng = random.Random(seed)
    problem = ContingentProblem("random")
    rooms = [Object(f"room{number}", ROOM) for number in range(rng.randint(2, 5))]
    problem.add_objects(rooms)
    _add_moves(problem, rooms, rng)
    hidden = _add_hidden_facts(problem, rooms, rng)
    _constrain(problem, hidden, rng)
    _add_tasks(problem, rooms, hidden, rng)
    return problem


def _add_moves(problem: ContingentProblem, rooms: list[Object], rng: random.Random) -> None:
    for fluent in (AT, DOOR, CHARGED):
        problem.add_fluent(fluent, default_initial_value=False)
    problem.set_initial_value(AT(rng.choice(rooms)), True)
    for number, there in enumerate(rooms[1:], 1):
        here = rng.choice(rooms[:number])
        problem.set_initial_value(DOOR(here, there), True)
        problem.set_initial_value(DOOR(there, here), True)
    go = InstantaneousAction("go", x=ROOM, y=ROOM)
    go.add_precondition(And(AT(go.x), DOOR(go.x, go.y)))
    go.add_effect(AT(go.x), False)
    go.add_effect(AT(go.y), True)
    charge = InstantaneousAction("charge")
    charge.add_effect(CHARGED, True)
    problem.add_actions([go, charge])


def _add_hidden_facts(problem: ContingentProblem, rooms: list[Object], rng: random.Random) -> list[FNode]:
    """Adds 8 to 10 hidden facts with sensing actions, and actions that set or flip some of the facts."""
    hidden: list[FNode] = []
    while len(hidden) < 8:
        fluent = Fluent(f"hidden{len(hidden)}", x=ROOM)
        problem.add_fluent(fluent)
        hidden += [fluent(room) for room in rooms]
        look = SensingAction(f"look_{fluent.name}", x=ROOM)
        look.add_observed_fluent(fluent(look.x))
        if rng.random() < 0.7:
            look.add_precondition(AT(look.x))
        problem.add_action(look)
        change = InstantaneousAction(f"change_{fluent.name}", x=ROOM)
        change.add_precondition(AT(change.x))
        kind = rng.choice(["set", "flip", "none", "none", "none"])
        if kind == "set":
            change.add_effect(fluent(change.x), rng.random() < 0.5)
        elif kind == "flip":
            change.add_effect(fluent(change.x), False, fluent(change.x))
            change.add_effect(fluent(change.x), True, Not(fluent(change.x)))
        if change.effects:
            problem.add_action(change)
    return hidden


def _constrain(problem: ContingentProblem, hidden: list[FNode], rng: random.Random) -> None:
    """Constrains the initial values, all in accordance with one initial state."""
    literals = [rng.choice([fact, Not(fact)]) for fact in hidden]  # that hold there
    for fact in hidden:
        problem.add_unknown_initial_constraint(fact)
    for _ in range(rng.randint(0, 3)):
        first, *others = rng.sample(literals, rng.randint(2, 5))
        problem.add_oneof_initial_constraint([first, *(Not(other).simplify() for other in others)])
    for _ in range(rng.randint(0, 4)):
        first, *others = rng.sample(literals, rng.randint(2, 4))
        problem.add_or_initial_constraint([first, *(rng.choice([other, Not(other)]) for other in others)])


def _add_tasks(problem: ContingentProblem, rooms: list[Object], hidden: list[FNode], rng: random.Random) -> None:
    """Adds one to four tasks. Each has one action for each case, or one with conditional effects for all."""
    for number in range(rng.randint(1, 4)):
        done = Fluent(f"done{number}")
        problem.add_fluent(done, default_initial_value=False)
        problem.add_goal(done)
        cases = _cases(rng.sample(hidden, rng.randint(1, 3)), rng)
        if rng.random() < 0.15:
            action = InstantaneousAction(f"do{number}")
            for case in cases:
                action.add_effect(done, True, And(case))
            problem.add_action(action)
            continue
        for name, case in enumerate(cases):
            action = InstantaneousAction(f"do{number}_{name}")
            for condition in case:
                action.add_precondition(condition)
            if rng.random() < 0.7:
                action.add_precondition(AT(rng.choice(rooms)))
            if rng.random() < 0.3:
                action.add_precondition(CHARGED)
                action.add_effect(CHARGED, False)
            action.add_effect(done, True)
            if rng.random() < 0.3:  # an effect that never happens
                fact = rng.choice(hidden)
                action.add_effect(fact, rng.random() < 0.5, And(fact, Not(fact)))
            problem.add_action(action)


def _cases(facts: list[FNode], rng: random.Random) -> list[list[FNode]]:
    """Conjunctions of literals over `facts`, of which exactly one holds whatever the values are."""
    if not facts or rng.random() < 0.15:
        return [[]]
    first, *others = facts
    return [[literal, *case] for literal in (first, Not(first)) for case in _cases(others, rng)]
