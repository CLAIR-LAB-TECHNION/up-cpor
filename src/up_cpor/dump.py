# SPDX-License-Identifier: GPL-3.0-or-later
"""What the planner works with, in a form that can be written as JSON and read by people."""

from collections.abc import Iterable, Mapping
from typing import Any

from unified_planning.model import FNode
from unified_planning.plans import ActionInstance

from up_cpor import _core
from up_cpor._core import Formula, Literal
from up_cpor.grounding import GroundProblem, observed_value


def problem(core: _core.Problem, deadline: _core.Deadline | None = None) -> dict[str, Any]:
    """The facts, the initial condition, the actions and the goal of a problem.

    Raises Interrupted when the deadline has passed.
    """
    deadline = deadline or _core.Run().deadline
    actions = []
    for action in core.actions:
        deadline.check()
        entry: dict[str, Any] = {"name": action.name, "precondition": core.text(action.precondition)}
        if action.observed is None:
            entry["effects"] = [
                {
                    "fact": core.fact_names[write.fact],
                    "true_if": core.text(write.add_condition),
                    "false_if": core.text(write.delete_condition),
                }
                for write in action.writes
            ]
        else:
            entry["observes"] = core.fact_names[action.observed]
        actions.append(entry)
    return {
        "facts": core.fact_names,
        "known": _texts(core, core.known.literals()),
        "constraints": [core.text(constraint) for constraint in core.constraints],
        "oneofs": [_texts(core, oneof) for oneof in core.oneofs],
        "actions": actions,
        "goal": core.text(core.goal),
    }


def belief(problem: GroundProblem, history: Iterable[tuple[ActionInstance, Mapping[FNode, FNode]]]) -> dict[str, Any]:
    """What is known after a history of actions and what was observed after each of them, and one possible world."""
    core = problem.core
    belief: _core.Belief = _core.RegressionBelief(core, _core.Run())
    steps = []
    for action, reported in history:
        number = problem.number_of(action)
        if number is None:
            raise ValueError(f"{action} is not an action of the ground problem")
        value = observed_value(action, reported)
        belief = belief.apply(number) if value is None else belief.observe(Literal(core.action(number).observed, value))
        steps.append({"action": str(action), "observed": value})
    literals = [Literal(fact, value) for fact in range(len(core.fact_names)) for value in (True, False)]
    world = belief.world([])
    return {
        "history": steps,
        "known": _texts(core, [literal for literal in literals if belief.entails(Formula(literal))]),
        "world": world and {"initial": _true_facts(core, world.initial), "now": _true_facts(core, world.current)},
    }


def plan_graph(core: _core.Problem, graph: _core.PlanGraph, deadline: _core.Deadline | None = None) -> dict[str, Any]:
    """The plan graph as far as it was built.

    A successor is the number of a node, "goal" where the goal is known, or "open" where nothing was planned yet.
    Raises Interrupted when the deadline has passed.
    """
    deadline = deadline or _core.Run().deadline
    special = {_core.PlanGraph.GOAL: "goal", _core.PlanGraph.OPEN: "open"}
    nodes = []
    for number, (chosen, *successors) in enumerate(graph.nodes.tolist()):
        deadline.check()
        action = core.action(chosen)
        after = [special.get(successor, successor) for successor in successors]
        entry: dict[str, Any] = {"node": number, "action": action.name}
        if action.observed is None:
            entry["next"] = after[0]
        else:
            entry["if_false"], entry["if_true"] = after
        nodes.append(entry)
    return {"root": special.get(graph.root, graph.root), "nodes": nodes}


def requirements(core: _core.Problem, needs: _core.Requirements) -> dict[str, Any]:
    """What a finished node of a plan graph needs to be reused."""
    return {
        "known": _texts(core, needs.known.literals()),
        "hidden": [core.fact_names[fact] for fact in needs.hidden],
        "proofs": [
            {"of": core.text(Formula(literal)), "from": [_texts(core, observed) for observed in sets]}
            for literal, sets in needs.observations.items()
        ],
    }


def _texts(core: _core.Problem, literals: Iterable[Literal]) -> list[str]:
    return [core.text(Formula(literal)) for literal in literals]


def _true_facts(core: _core.Problem, state: _core.State) -> list[str]:
    return [name for fact, name in enumerate(core.fact_names) if state[fact]]
