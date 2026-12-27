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
"""How often each assignment to some of the atoms occurs."""


def is_consistent(assignment: frozenset[tuple[str, bool]]) -> bool:
    return len(dict(assignment)) == len(assignment)


def number_of_initial_states(problem: ContingentProblem) -> int:
    """How many assignments to the hidden atoms satisfy the initial constraints.

    At first there is a table for every constraint. Then one atom after the other is removed: the tables that have it
    are joined, and the rows that differ only in this atom are added up.
    """
    remover = ExpressionQuantifiersRemover(problem.environment)

    def table(members: list[FNode], choices: Iterable[Iterable[bool]]) -> Table:
        """The assignments with which the members have the values of one of `choices`."""
        members = [remover.remove_quantifiers(member, problem) for member in members]
        literals = [(str(m.arg(0)), False) if m.is_not() else (str(m), True) for m in members]
        rows = {
            frozenset((atom, sign == holds) for (atom, sign), holds in zip(literals, choice, strict=True))
            for choice in choices
        }
        return Table(filter(is_consistent, rows))

    def atoms(table: Table) -> set[str]:
        return {atom for atom, _ in next(iter(table), ())}

    tables = [Table([frozenset({("true", True), ("false", False)})])]
    for members in problem.or_constraints:
        tables.append(table(members, filter(any, product([True, False], repeat=len(members)))))
    for members in problem.oneof_constraints:
        positions = range(len(members))
        tables.append(table(members, [[i == j for j in positions] for i in positions]))
    while scopes := [*filter(None, map(atoms, tables))]:
        # The atom that occurs with the fewest others keeps the tables small.
        atom = min(set().union(*scopes), key=lambda a: len(set().union(*(scope for scope in scopes if a in scope))))
        joined = Table([frozenset()])
        for other in [table for table in tables if atom in atoms(table)]:
            joined = Table({a | b: joined[a] * other[b] for a in joined for b in other if is_consistent(a | b)})
        tables = [table for table in tables if atom not in atoms(table)]
        tables.append(Table())
        for row, number in joined.items():
            tables[-1][row - {(atom, True), (atom, False)}] += number
    return prod(table[frozenset()] for table in tables)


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
