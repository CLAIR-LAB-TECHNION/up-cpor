# SPDX-License-Identifier: GPL-3.0-or-later
"""What the manifest says about the problems is true, according to their files and to unified-planning alone."""

import tomllib
from collections import Counter
from collections.abc import Iterable
from itertools import product
from math import prod
from operator import itemgetter
from pathlib import Path
from typing import Any

import pytest
from unified_planning.model import FNode
from unified_planning.model.contingent import ContingentProblem
from unified_planning.model.walkers import ExpressionQuantifiersRemover
from unified_planning.shortcuts import FALSE, And, Exists, Fluent, Forall, Not, Object, Or, UserType, Variable

from end_to_end.belief_space import BeliefSpace
from end_to_end.executions import load

BENCHMARKS = Path(__file__).resolve().parents[3] / "benchmarks"
MANIFEST = tomllib.loads((BENCHMARKS / "manifest.toml").read_text())
PROBLEMS = MANIFEST["problem"]


def dead_ends(entry: dict[str, Any]) -> bool:
    return bool(MANIFEST["domains"][entry["family"]]["dead_ends"])


def test_manifest_lists_every_problem_and_family_once() -> None:
    files = [entry[key] for entry in PROBLEMS if "builder" not in entry for key in ("domain", "problem")]
    folders = [f"{entry['suite']}/{entry['name']}" for entry in PROBLEMS if "builder" not in entry]
    assert files == [f"{folder}/{name}.pddl" for folder in folders for name in ("domain", "problem")]
    assert sorted(files) == sorted(str(path.relative_to(BENCHMARKS)) for path in BENCHMARKS.glob("*/*/*.pddl"))
    assert len({entry["name"] for entry in PROBLEMS}) == len(PROBLEMS)
    assert {entry["family"] for entry in PROBLEMS} == set(MANIFEST["domains"])


def test_expected_statuses_follow_from_solutions_and_dead_ends() -> None:
    statuses = {
        (True, False): ["SOLVED_SATISFICING"],
        (True, True): ["SOLVED_SATISFICING", "UNSOLVABLE_INCOMPLETELY"],
        (False, True): ["UNSOLVABLE_INCOMPLETELY"],
    }
    for entry in PROBLEMS:
        if entry.get("parses", True):
            assert entry["expected"] in (statuses[entry["solvable"], dead_ends(entry)], ["UNSUPPORTED_PROBLEM"]), entry
        else:
            assert entry["expected"] == [], entry


def test_problems_with_few_initial_states_are_small() -> None:
    """So far none of them takes long."""
    few = [entry["name"] for entry in PROBLEMS if entry["initial_worlds"] <= 256 and entry.get("parses", True)]
    assert few == [entry["name"] for entry in PROBLEMS if entry.get("small")]


Table = Counter[frozenset[tuple[str, bool]]]
"""How often each assignment to some formulas occurs."""


def is_consistent(assignment: frozenset[tuple[str, bool]]) -> bool:
    return len(dict(assignment)) == len(assignment)


def number_of_initial_states(problem: ContingentProblem) -> int:
    """How many assignments to the hidden atoms satisfy the initial constraints.

    At first there is a table for every constraint, on its members, and one for every member, which has its value for
    each assignment to its atoms. Then one formula after the other is removed: the tables that have it are joined, and
    the rows that differ only in this formula are added up.
    """
    remover = ExpressionQuantifiersRemover(problem.environment)

    def expanded(constraints: list[list[FNode]]) -> list[list[FNode]]:
        return [[remover.remove_quantifiers(member, problem) for member in members] for members in constraints]

    def table(formulas: list[FNode], choices: Iterable[Iterable[bool]]) -> Table:
        return Table({frozenset(zip(map(str, formulas), choice, strict=True)) for choice in choices})

    def values(member: FNode) -> Table:
        atoms: list[Any] = [*problem.environment.free_vars_extractor.get(member)]
        choices = []
        for choice in product([True, False], repeat=len(atoms)):
            value = member.substitute(dict(zip(atoms, choice, strict=True))).simplify()
            choices.append((*choice, value.bool_constant_value()))
        return table([*atoms, member], choices)

    def formulas(table: Table) -> set[str]:
        return {formula for formula, _ in next(iter(table), ())}

    some, one = expanded(problem.or_constraints), expanded(problem.oneof_constraints)
    tables = [table(members, filter(any, product([True, False], repeat=len(members)))) for members in some]
    for members in one:
        positions = range(len(members))
        tables.append(table(members, [[i == j for j in positions] for i in positions]))
    tables += map(values, {member for members in some + one for member in members})
    while scopes := [*filter(None, map(formulas, tables))]:
        # The formula that occurs with the fewest others keeps the tables small.
        first = min(set().union(*scopes), key=lambda f: len(set().union(*(scope for scope in scopes if f in scope))))
        joined = Table([frozenset()])
        for other in [table for table in tables if first in formulas(table)]:
            joined = Table({a | b: joined[a] * other[b] for a in joined for b in other if is_consistent(a | b)})
        tables = [table for table in tables if first not in formulas(table)]
        tables.append(Table())
        for row, number in joined.items():
            tables[-1][row - {(first, True), (first, False)}] += number
    return prod(table[frozenset()] for table in tables)


THING, L, R = UserType("thing"), Fluent("l"), Fluent("r")
P, X = Fluent("p", x=THING), Variable("x", THING)


@pytest.mark.parametrize(
    ("some", "one", "number"),
    [
        ([L, Not(R)], [], 3),
        ([Or(L, R)], [], 3),
        ([And(L, Not(L)), FALSE()], [], 0),
        ([], [L, Not(L), FALSE()], 2),
        ([], [L, L], 0),
        ([], [And(L, R), Not(L)], 3),
        ([Exists(P(X), X)], [], 3),
        ([], [Forall(P(X), X), Not(And(L, R)), L], 9),
        ([Not(And(L, R))], [L, R], 2),
    ],
)
def test_counting_of_initial_states(some: list[Any], one: list[Any], number: int) -> None:
    problem = ContingentProblem()
    problem.add_fluents([L, R, P])
    problem.add_objects([Object("a", THING), Object("b", THING)])
    if some:
        problem.add_or_initial_constraint(some)
    if one:
        problem.add_oneof_initial_constraint(one)
    assert number_of_initial_states(problem) == number


@pytest.mark.parametrize("entry", PROBLEMS, ids=itemgetter("name"))
def test_initial_worlds(entry: dict[str, Any]) -> None:
    if entry.get("parses", True):
        assert number_of_initial_states(load(entry["name"])) == entry["initial_worlds"]
    else:
        with pytest.raises(SyntaxError):
            load(entry["name"])


@pytest.mark.filterwarnings("ignore:We cannot establish", "ignore:The Grounder used")
@pytest.mark.parametrize(
    "entry", [e for e in PROBLEMS if e["initial_worlds"] <= 7 and e.get("parses", True)], ids=itemgetter("name")
)
def test_solutions_and_dead_ends(entry: dict[str, Any]) -> None:
    """With more initial states, there can be too many beliefs to visit them all."""
    space = BeliefSpace(load(entry["name"]), 1000)
    assert space.is_complete
    assert (space.has_solution(), space.has_dead_ends()) == (entry["solvable"], dead_ends(entry))
