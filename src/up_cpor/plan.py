# SPDX-License-Identifier: GPL-3.0-or-later
"""Plan graphs of the core as contingent plans of unified-planning."""

from collections.abc import Callable, Hashable, Iterable, Iterator, Mapping
from typing import Any, TypeVar

from unified_planning.exceptions import UPUsageError
from unified_planning.model import FNode
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode

from up_cpor import _core
from up_cpor.grounding import GroundProblem, observation, possible_values

T = TypeVar("T")
Row = tuple[ActionInstance, dict[bool | None, int]]  # what to do at a node, and the rows of its successors


def contingent_plan(graph: _core.PlanGraph, problem: GroundProblem, deadline: _core.Deadline) -> ContingentPlan:
    """The plan that a finished graph is. Branches that share a node in the graph share it in the plan.

    Raises Interrupted when the deadline has passed.
    """
    environment = problem.original.environment
    if graph.root == _core.PlanGraph.GOAL:
        return ContingentPlan(None, environment)
    return ContingentPlan(_from_rows(_rows(graph, problem, deadline)), environment)


def _rows(graph: _core.PlanGraph, problem: GroundProblem, deadline: _core.Deadline) -> Iterator[Row]:
    """The nodes of a finished graph, each after its successors."""
    steps = graph.nodes
    rows: dict[int, int] = {}
    # No function or generator is made per node, because the process may crash if there is no memory for it:
    # https://github.com/python/cpython/issues/122752
    order = _successors_first(graph.root, lambda n: [after for after in (steps[n, 1], steps[n, 2]) if after >= 0], int)
    for number in order:
        deadline.check()
        instance = problem.actions[steps[number, 0]]
        after = zip(possible_values(instance), (steps[number, 1], steps[number, 2]), strict=False)
        rows[number] = len(rows)
        yield instance, {value: rows[n] for value, n in after if n != _core.PlanGraph.GOAL}


class PlanNode(ContingentPlanNode):
    """A node of a contingent plan in which branches may share nodes.

    It is made after its successors and cannot be changed. No method recurses or visits a shared node more than once.
    """

    __slots__ = ("_children", "_successors")  # released before the other attributes: see _from_rows()

    def __init__(self, action_instance: ActionInstance, successors: Mapping[bool | None, "PlanNode"]):
        """
        :param action_instance: What to do at the node.
        :param successors: Where to go on: after a sensing action by the observed value, after any other action for
            None. The plan ends where there is no successor.
        """
        super().__init__(action_instance)
        self._successors = dict(successors)
        self._children.extend([(observation(action_instance, value), node) for value, node in successors.items()])
        self._hash = super().__hash__()  # the same as that of an equal ContingentPlanNode
        parts = frozenset([(value, node._digest) for value, node in successors.items()])
        # Collides less, and does not depend on the action's definition, which the user may still change.
        self._digest: int = hash((action_instance.action.name, action_instance.actual_parameters, parts))
        self._earlier: tuple[list[PlanNode], ...] = ()

    @property
    def children(self) -> list[tuple[dict[FNode, FNode], ContingentPlanNode]]:
        """The observations with the nodes that follow them. The list and the observations are copies."""
        return [(dict(observed), node) for observed, node in self._children]

    def add_child(self, observation: dict[FNode, FNode], node: ContingentPlanNode) -> None:
        raise UPUsageError("a node of a finished plan cannot be changed")

    def replace_action_instances(
        self, replace_function: Callable[[ActionInstance], ActionInstance | None]
    ) -> "PlanNode":
        rows: list[Row] = []
        numbers: dict[int, int] = {}
        for node in self._nodes():
            successors = {value: numbers[id(successor)] for value, successor in node._successors.items()}
            instance = replace_function(node.action_instance)
            if instance is not None:
                numbers[id(node)] = len(rows)
                rows.append((instance, successors))
            elif None in successors:
                numbers[id(node)] = successors[None]
            else:
                raise UPUsageError(f"{node.action_instance} cannot be removed: it is a sensing action or the last one")
        return _from_rows(rows)

    def __eq__(self, other: object) -> bool:
        if not isinstance(other, ContingentPlanNode) or (isinstance(other, PlanNode) and self._digest != other._digest):
            return False
        pairs: list[tuple[ContingentPlanNode, ContingentPlanNode]] = [(self, other)]
        compared: set[tuple[int, int]] = set()
        while pairs:
            left, right = pairs.pop()
            if left is right or (id(left), id(right)) in compared:
                continue
            compared.add((id(left), id(right)))
            if not left.action_instance.is_semantically_equivalent(right.action_instance):
                return False
            children, others = ({frozenset(o.items()): child for o, child in n.children} for n in (left, right))
            if len(left.children) != len(right.children) or children.keys() != others.keys():
                return False
            pairs.extend((child, others[observed]) for observed, child in children.items())
        return True

    def __hash__(self) -> int:
        return self._hash

    def __contains__(self, item: object) -> bool:
        return isinstance(item, ActionInstance) and any(
            item.is_semantically_equivalent(node.action_instance) for node in self._nodes()
        )

    def __reduce__(self) -> tuple[Any, ...]:
        nodes = self._nodes()
        numbers = {id(node): number for number, node in enumerate(nodes)}
        rows = [(n.action_instance, {value: numbers[id(s)] for value, s in n._successors.items()}) for n in nodes]
        return _from_rows, (rows,)

    def _nodes(self) -> list["PlanNode"]:
        """All nodes of the plan that starts here, each after its successors."""
        return _successors_first(self, lambda node: node._successors.values(), id)


def _from_rows(rows: Iterable[Row]) -> PlanNode:
    """The node of the last row. Every row comes after those of its successors.

    Python 3.13 and later free a chain of objects recursively, which ends the process if the stack is small, or if there
    is no memory for it to grow. So every node also keeps the parts of 100 nodes that are complete when it is made, and
    releases them after its successors: only nodes of one part are freed recursively, and the parts one by one.
    """
    nodes: list[PlanNode] = []
    parts: tuple[list[PlanNode], ...] = ()
    for instance, successors in rows:
        if nodes and len(nodes) % 100 == 0:
            parts = (*parts, nodes[-100:])
        nodes.append(PlanNode(instance, {value: nodes[row] for value, row in successors.items()}))
        nodes[-1]._earlier = parts
    return nodes[-1]


def _successors_first(root: T, successors: Callable[[T], Iterable[T]], key: Callable[[T], Hashable]) -> list[T]:
    """What can be reached in an acyclic graph, each node once and after its successors; `key` tells nodes apart."""
    order: list[T] = []
    visited: set[Hashable] = set()
    stack = [(root, False)]
    while stack:
        node, are_successors_done = stack.pop()
        if are_successors_done:
            order.append(node)
        elif key(node) not in visited:
            visited.add(key(node))
            stack.append((node, True))
            stack.extend([(successor, False) for successor in successors(node)])
    return order
