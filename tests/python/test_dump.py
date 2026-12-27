# SPDX-License-Identifier: GPL-3.0-or-later
"""The dumps that show what the planner works with."""

import json
from typing import Any
from unittest.mock import Mock

import pytest
from unified_planning.exceptions import UPUsageError
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.plans import ActionInstance
from unified_planning.shortcuts import FALSE, TRUE, Fluent, InstantaneousAction, Not, Or, UserType

from up_cpor import _core, dump
from up_cpor.engine import DEFAULT_COMPONENTS
from up_cpor.grounding import GroundProblem, ground

Q, P, R, NEW, DONE = (Fluent(name) for name in ("q", "p", "r", "new", "done"))
SENSOR = UserType("sensor")


def problem(finish_if: Any = P) -> GroundProblem:
    """Exactly one of p and q holds, and looking at q tells which. `swap` makes p true; `finish` needs `finish_if`."""
    result = ContingentProblem()
    for fluent in (Q, P, R, NEW, DONE):
        result.add_fluent(fluent, default_initial_value=fluent is NEW)
    result.add_oneof_initial_constraint([P, Q])
    result.add_oneof_initial_constraint([Not(Q), Not(P)])
    result.add_or_initial_constraint([P, Not(R)])
    result.add_or_initial_constraint([Not(Q), Not(R)])
    result.add_object("eye", SENSOR)
    look = SensingAction("look", by=SENSOR)
    look.add_observed_fluent(Q())
    swap = InstantaneousAction("swap")
    swap.add_precondition(Not(P))
    swap.add_effect(P, True)
    swap.add_effect(Q, False, R)
    swap.add_effect(NEW, False)
    finish = InstantaneousAction("finish")
    finish.add_precondition(finish_if)
    finish.add_effect(DONE, True)
    result.add_actions([swap, look, finish])
    result.add_goal(DONE)
    return ground(result)


def test_a_problem():
    core = problem(Or(P, Not(R))).core
    assert json.loads(json.dumps(dump.problem(core))) == {
        "facts": ["q", "p", "r", "new", "done"],
        "known": ["new", "not done"],
        "constraints": ["(p or not r)", "(not q or not r)"],
        "oneofs": [["p", "q"], ["not q", "not p"]],
        "actions": [
            {
                "name": "swap",
                "precondition": "not p",
                "effects": [
                    {"fact": "q", "true_if": "false", "false_if": "r"},
                    {"fact": "p", "true_if": "true", "false_if": "false"},
                    {"fact": "new", "true_if": "false", "false_if": "true"},
                ],
            },
            {"name": "look(eye)", "precondition": "true", "observes": "q"},
            {
                "name": "finish",
                "precondition": "(p or not r)",
                "effects": [{"fact": "done", "true_if": "true", "false_if": "false"}],
            },
        ],
        "goal": "done",
    }


def test_a_belief():
    of = problem()
    actions = {a.action.name: a for a in of.actions}
    assert dump.belief(of, []) == {
        "history": [],
        "known": ["new", "not done"],
        "world": {"initial": ["p", "new"], "now": ["p", "new"]},
    }
    history = [(actions["look"], {Q(): TRUE()}), (actions["swap"], {})]
    assert json.loads(json.dumps(dump.belief(of, history))) == {
        "history": [{"action": "look(eye)", "observed": True}, {"action": "swap", "observed": None}],
        "known": ["q", "p", "not r", "not new", "not done"],
        "world": {"initial": ["q", "new"], "now": ["q", "p"]},
    }
    impossible = [*history, (actions["look"], {Q(): FALSE()})]
    without_world = dump.belief(of, impossible)
    assert (without_world["history"][-1], without_world["world"]) == ({"action": "look(eye)", "observed": False}, None)
    with pytest.raises(UPUsageError):
        dump.belief(of, [(actions["look"], {})])
    with pytest.raises(ValueError, match="other"):
        dump.belief(of, [(ActionInstance(InstantaneousAction("other")), {})])


def cpor(core: _core.Problem, reuse: bool = True) -> _core.CporPlanner:
    run = _core.Run()
    online = _core.OnlinePlanner(core, DEFAULT_COMPONENTS.classical_planner, _core.RandomSampler(core), 2, run)
    return _core.CporPlanner(online, _core.RegressionBelief(core, run), reuse=reuse)


def test_a_plan_graph():
    core = problem().core
    planner = cpor(core)
    assert dump.plan_graph(core, planner.graph) == {"root": "open", "nodes": []}
    planner.solve()
    graph = json.loads(json.dumps(dump.plan_graph(core, planner.graph)))
    assert graph["root"] == 0
    look, *others = graph["nodes"]
    assert look["action"] == "look(eye)"
    finish, swap = (next(node for node in others if node["action"] == name) for name in ("finish", "swap"))
    assert (look["if_false"], look["if_true"]) == (finish["node"], swap["node"])
    assert (finish["next"], swap["next"]) == ("goal", finish["node"])


def test_a_plan_graph_without_actions():
    core = _core.Problem([])  # its goal always holds
    planner = cpor(core)
    planner.solve()
    assert dump.plan_graph(core, planner.graph) == {"root": "goal", "nodes": []}


def test_requirements():
    """They say what a belief must satisfy for the plan from a node on to be used. There can be several ways to find out
    the same: p holds exactly if q or r does."""
    either = ContingentProblem()
    for fluent in (P, Q, R, DONE):
        either.add_fluent(fluent, default_initial_value=False)
    clauses: list[list[Any]] = [[P, Not(Q)], [P, Not(R)], [Not(P), Q, R]]
    for clause in clauses:
        either.add_or_initial_constraint(clause)
    for fluent in (Q, R):
        look = SensingAction(f"look_at_{fluent.name}")
        look.add_observed_fluent(fluent())
        either.add_action(look)
    make = InstantaneousAction("make")
    make.add_precondition(Not(P))
    make.add_effect(P, True)
    finish = InstantaneousAction("finish")
    finish.add_precondition(P)
    finish.add_effect(DONE, True)
    either.add_actions([make, finish])
    either.add_goal(DONE)
    core = ground(either).core
    planner = cpor(core)
    planner.solve()
    assert json.loads(json.dumps(dump.requirements(core, planner.requirements(0)))) == {
        "known": [],
        "hidden": ["p", "q", "r"],
        "proofs": [{"of": "p", "from": [["q"], ["not q", "r"]]}, {"of": "not p", "from": [["not q", "not r"]]}],
    }
    known = [dump.requirements(core, planner.requirements(node))["known"] for node in range(len(planner.graph))]
    assert sorted(known) == [[], [], ["not p"], ["p"]]
    without_reuse = cpor(core, reuse=False)
    without_reuse.solve()
    assert without_reuse.requirements(0) is None


def test_a_time_limit():
    """It is checked again and again."""
    core = problem().core
    planner = cpor(core)
    planner.solve()
    for call in (lambda limit: dump.plan_graph(core, planner.graph, limit), lambda limit: dump.problem(core, limit)):
        for checks in (1, 2, 3):
            limit = Mock(check=Mock(side_effect=[None] * (checks - 1) + [_core.Interrupted]))
            with pytest.raises(_core.Interrupted):
                call(limit)
