# SPDX-License-Identifier: GPL-3.0-or-later
from unified_planning.model import Fluent
from unified_planning.model.contingent import SensingAction
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode
from unified_planning.shortcuts import FALSE, TRUE, Not

from harness.plan_graph import Edge, PlanGraph, PlanNode


def test_shared_nodes_stay_shared_and_json_keeps_everything() -> None:
    seen = Fluent("seen")
    root, middle, last = (ContingentPlanNode(ActionInstance(SensingAction(name))) for name in ("a", "b", "c"))
    root.add_child({seen(): TRUE()}, last)
    root.add_child({seen(): FALSE()}, middle)
    middle.add_child({}, last)
    graph = PlanGraph.from_plan(ContingentPlan(root))
    assert graph == PlanGraph(
        [
            PlanNode("a", (), [Edge(((("seen",), True),), 1), Edge(((("seen",), False),), 2)]),
            PlanNode("c", ()),
            PlanNode("b", (), [Edge((), 1)]),
        ]
    )
    assert PlanGraph.from_json(graph.to_json()) == graph


def test_child_that_is_not_keyed_by_a_fluent() -> None:
    root = ContingentPlanNode(ActionInstance(SensingAction("a")))
    root.add_child({Not(Fluent("seen")): TRUE()}, ContingentPlanNode(ActionInstance(SensingAction("b"))))
    assert PlanGraph.from_plan(ContingentPlan(root)).nodes[0].edges == [Edge(((("(not seen)",), True),), 1)]


def test_plan_without_actions() -> None:
    assert PlanGraph.from_plan(ContingentPlan(None)) == PlanGraph([])
