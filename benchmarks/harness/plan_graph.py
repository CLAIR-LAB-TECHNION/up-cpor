# SPDX-License-Identifier: GPL-3.0-or-later
"""A contingent plan as a list of nodes, the form in which plans are stored and validated."""

from __future__ import annotations

import hashlib
import json
from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from unified_planning.model import FNode
    from unified_planning.plans import ContingentPlan

Atom = tuple[str, ...]
"""A ground fluent: its name, then the names of its arguments."""


@dataclass(frozen=True, slots=True)
class Edge:
    """An edge to the node `target`, taken when every atom of `observation` has the given value.

    A value that is not a Boolean constant is kept as text.
    """

    observation: tuple[tuple[Atom, bool | str], ...]
    target: int


@dataclass(slots=True)
class PlanNode:
    action: str
    parameters: tuple[str, ...]
    edges: list[Edge] = field(default_factory=list)


@dataclass(slots=True)
class PlanGraph:
    """The nodes of a plan. The first one is the root; a plan without actions has no nodes."""

    nodes: list[PlanNode]

    @classmethod
    def from_plan(cls, plan: ContingentPlan) -> PlanGraph:
        """Convert a unified-planning plan. A node object that is shared there becomes one node here."""
        if plan.root_node is None:
            return cls([])
        order = [plan.root_node]
        index = {id(plan.root_node): 0}
        nodes = []
        for source in order:  # `order` grows while its nodes are visited
            instance = source.action_instance
            node = PlanNode(instance.action.name, tuple(str(p) for p in instance.actual_parameters))
            for observation, child in source.children:
                if id(child) not in index:
                    index[id(child)] = len(order)
                    order.append(child)
                values = tuple((_atom(fluent), _value(value)) for fluent, value in observation.items())
                node.edges.append(Edge(values, index[id(child)]))
            nodes.append(node)
        return cls(nodes)

    @classmethod
    def from_json(cls, data: list[dict[str, Any]]) -> PlanGraph:
        return cls(
            [
                PlanNode(
                    node["action"],
                    tuple(node["parameters"]),
                    [Edge(tuple((tuple(a), v) for a, v in seen), target) for seen, target in node["edges"]],
                )
                for node in data
            ]
        )

    def to_json(self) -> list[dict[str, Any]]:
        return [
            {
                "action": node.action,
                "parameters": list(node.parameters),
                "edges": [[[[list(a), v] for a, v in e.observation], e.target] for e in node.edges],
            }
            for node in self.nodes
        ]


def digest(plan: list[dict[str, Any]]) -> str:
    """A hash of what `PlanGraph.to_json` returned."""
    return hashlib.sha256(json.dumps(plan).encode()).hexdigest()


def _atom(expression: FNode) -> Atom:
    """The atom of a fluent expression. Any other expression becomes a name that no fluent has."""
    if not expression.is_fluent_exp():
        return (str(expression),)
    return (expression.fluent().name, *(str(argument) for argument in expression.args))


def _value(expression: FNode) -> bool | str:
    return expression.bool_constant_value() if expression.is_bool_constant() else str(expression)
