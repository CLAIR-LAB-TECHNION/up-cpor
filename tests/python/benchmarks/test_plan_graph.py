# SPDX-License-Identifier: GPL-3.0-or-later
from typing import Any

from unified_planning.model import Fluent, Object
from unified_planning.model.contingent import SensingAction
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode
from unified_planning.shortcuts import FALSE, TRUE, BoolType, Int, IntType, Not, ObjectExp, UserType

from harness.plan_graph import Edge, PlanGraph, PlanNode, digest


def test_shared_nodes_stay_shared_and_json_keeps_everything() -> None:
    room = UserType("room")
    x, y = (ObjectExp(Object(name, room)) for name in ("x", "y"))
    door = Fluent("door", BoolType(), start=room, end=room)(y, x)
    move = SensingAction("a", start=room, over=room, end=room)
    root = ContingentPlanNode(ActionInstance(move, (y, x, y)))
    middle, last = (ContingentPlanNode(ActionInstance(SensingAction(name))) for name in ("b", "c"))
    root.add_child({door: TRUE()}, last)
    root.add_child({door: FALSE()}, middle)
    middle.add_child({door: TRUE()}, last)
    last.add_child({}, root)
    graph = PlanGraph.from_plan(ContingentPlan(root))
    atom = ("door", "y", "x")
    assert graph == PlanGraph(
        [
            PlanNode("a", ("y", "x", "y"), [Edge(((atom, True),), 1), Edge(((atom, False),), 2)]),
            PlanNode("c", (), [Edge((), 0)]),
            PlanNode("b", (), [Edge(((atom, True),), 1)]),
        ]
    )
    assert PlanGraph.from_json(graph.to_json()) == graph


def test_child_that_is_not_keyed_by_a_fluent_with_a_boolean() -> None:
    root = ContingentPlanNode(ActionInstance(SensingAction("a")))
    observation = {Not(Fluent("seen")): TRUE(), Fluent("level", IntType())(): Int(3)}
    root.add_child(observation, ContingentPlanNode(ActionInstance(SensingAction("b"))))
    graph = PlanGraph.from_plan(ContingentPlan(root))
    assert graph.nodes[0].edges == [Edge(((("(not seen)",), True), (("level",), "3")), 1)]
    assert PlanGraph.from_json(graph.to_json()) == graph


def test_digest_tells_plans_apart() -> None:
    def plan(
        action: str = "look",
        argument: str = "x",
        values: tuple[bool, bool] = (True, False),
        targets: tuple[int, int] = (1, 2),
        others: tuple[str, str] = ("go", "stay"),
    ) -> list[dict[str, Any]]:
        edges = [Edge(((("door", "x"), value),), target) for value, target in zip(values, targets, strict=True)]
        root = PlanNode(action, (argument,), edges)
        return PlanGraph([root, *(PlanNode(name, ()) for name in others)]).to_json()

    different = [
        plan(action="listen"),
        plan(argument="y"),
        plan(values=(False, True)),
        plan(targets=(2, 1)),
        plan(others=("stay", "go")),
        plan(others=("go", "wait")),
    ]
    assert digest(plan()) == digest(plan())
    assert digest(plan()) not in map(digest, different)
    in_every_process = "4f53cda18c2baa0c0354bb5f9a3ecbe5ed12ab4d8e11ba873c2f11161202b945"
    assert digest([]) == in_every_process


def test_plan_without_actions() -> None:
    assert PlanGraph.from_plan(ContingentPlan(None)) == PlanGraph([])
