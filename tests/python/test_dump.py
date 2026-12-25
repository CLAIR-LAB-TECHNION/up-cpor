# SPDX-License-Identifier: GPL-3.0-or-later
"""The dumps that show what the planner works with."""

import json
from typing import Any

import pytest
from unified_planning.exceptions import UPUsageError
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.plans import ActionInstance
from unified_planning.shortcuts import FALSE, TRUE, Fluent, InstantaneousAction, Not, Or

from up_cpor import _core, dump
from up_cpor.engine import DEFAULT_COMPONENTS
from up_cpor.grounding import GroundProblem, ground

P, Q, R, DONE = (Fluent(name) for name in ("p", "q", "r", "done"))


def problem(finish_if: Any = P) -> GroundProblem:
    """Exactly one of p and q holds, and looking at q tells which. `swap` makes p true; `finish` needs `finish_if`."""
    result = ContingentProblem()
    for fluent in (P, Q, R, DONE):
        result.add_fluent(fluent, default_initial_value=False)
    result.add_oneof_initial_constraint([P, Q])
    result.add_or_initial_constraint([P, Not(R)])
    look = SensingAction("look")
    look.add_observed_fluent(Q())
    swap = InstantaneousAction("swap")
    swap.add_precondition(Not(P))
    swap.add_effect(P, True)
    finish = InstantaneousAction("finish")
    finish.add_precondition(finish_if)
    finish.add_effect(DONE, True)
    result.add_actions([look, swap, finish])
    result.add_goal(DONE)
    return ground(result)


def test_a_problem():
    core = problem(Or(P, Not(R))).core
    assert json.loads(json.dumps(dump.problem(core))) == {
        "facts": ["p", "q", "r", "done"],
        "known": ["not done"],
        "constraints": ["(p or not r)"],
        "oneofs": [["p", "q"]],
        "actions": [
            {"name": "look", "precondition": "true", "observes": "q"},
            {
                "name": "swap",
                "precondition": "not p",
                "effects": [{"fact": "p", "true_if": "true", "false_if": "false"}],
            },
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
        "known": ["not done"],
        "world": {"initial": ["q"], "now": ["q"]},
    }
    history = [(actions["look"], {Q(): TRUE()}), (actions["swap"], {})]
    assert json.loads(json.dumps(dump.belief(of, history))) == {
        "history": [{"action": "look", "observed": True}, {"action": "swap", "observed": None}],
        "known": ["p", "q", "not r", "not done"],
        "world": {"initial": ["q"], "now": ["p", "q"]},
    }
    impossible = [*history, (actions["look"], {Q(): FALSE()})]
    assert dump.belief(of, impossible)["world"] is None
    with pytest.raises(UPUsageError):
        dump.belief(of, [(actions["look"], {})])
    with pytest.raises(ValueError, match="other"):
        dump.belief(of, [(ActionInstance(InstantaneousAction("other")), {})])


def test_a_plan_graph():
    """A finished node says what a belief must satisfy for the plan from there on to be used."""
    core = problem().core
    run = _core.Run()
    online = _core.OnlinePlanner(core, DEFAULT_COMPONENTS.classical_planner, _core.RandomSampler(core), 2, run)
    planner = _core.CporPlanner(online, _core.RegressionBelief(core, run))
    assert dump.plan_graph(core, planner) == {"root": "open", "nodes": []}
    planner.solve()
    graph = json.loads(json.dumps(dump.plan_graph(core, planner)))
    assert graph["root"] == 0
    look, *others = graph["nodes"]
    assert look["action"] == "look"
    assert look["needs"]["known"] == []
    assert look["needs"]["hidden"] == ["p", "q"]
    proofs = {proof["of"]: proof["from"] for proof in look["needs"]["proofs"]}
    assert proofs == {"p": [["not q"]], "not p": [["q"]]}
    finish, swap = (next(node for node in others if node["action"] == name) for name in ("finish", "swap"))
    assert (look["if_false"], look["if_true"]) == (finish["node"], swap["node"])
    assert (finish["next"], swap["next"]) == ("goal", finish["node"])
    assert finish["needs"]["known"] == ["p"]
