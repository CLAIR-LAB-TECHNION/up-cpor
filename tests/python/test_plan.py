# SPDX-License-Identifier: GPL-3.0-or-later
"""Contingent plans made from plan graphs, and what unified-planning does with them."""

import pickle
import re
import sys
from collections import OrderedDict
from dis import opname
from types import CodeType, SimpleNamespace
from typing import Any
from unittest.mock import Mock

import pytest
from unified_planning.environment import Environment
from unified_planning.exceptions import UPUsageError
from unified_planning.model import Fluent, InstantaneousAction, Object
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.plans import ActionInstance, ContingentPlan, ContingentPlanNode
from unified_planning.shortcuts import BoolType

from up_cpor import _core
from up_cpor.grounding import GroundProblem
from up_cpor.plan import PlanNode, contingent_plan

GOAL, OPEN = _core.PlanGraph.GOAL, _core.PlanGraph.OPEN


def problem() -> ContingentProblem:
    """`look` observes `not link(y, x)`; `act1` to `act5` have as many parameters as their name says."""
    result = ContingentProblem("p", Environment())
    thing = result.environment.type_manager.UserType("thing")
    link = Fluent("link", BoolType(), x=thing, y=thing, environment=result.environment)
    result.add_fluent(link, default_initial_value=False)
    result.add_objects([Object(f"o{i}", thing, result.environment) for i in range(1, 6)])
    look = SensingAction("look", x=thing, y=thing, _env=result.environment)
    look.add_observed_fluent(result.environment.expression_manager.Not(link(look.y, look.x)))
    result.add_action(look)
    for arity in range(6):
        parameters = OrderedDict((f"x{i}", thing) for i in range(arity))
        result.add_action(InstantaneousAction(f"act{arity}", parameters, _env=result.environment))
    return result


def instances(of: ContingentProblem) -> list[ActionInstance]:
    """act0 to act5 and, with the numbers 6 and 7, look(o1, o2) and look(o2, o1)."""
    objects = of.all_objects
    actions = [ActionInstance(of.action(f"act{arity}"), objects[:arity]) for arity in range(6)]
    return actions + [ActionInstance(of.action("look"), pair) for pair in (objects[:2], objects[1::-1])]


def exported(
    steps: list[tuple[int, int, int]], of: ContingentProblem | None = None, root: int = 0, deadline: Any = None
) -> Any:
    """The plan of a graph whose nodes are given as an action and the successors after False and after True."""
    of = of or problem()
    numbers = {(row, column): number for row, step in enumerate(steps) for column, number in enumerate(step)}
    graph = SimpleNamespace(root=root, nodes=numbers)
    return contingent_plan(graph, GroundProblem(of, None, [], instances(of), {}), deadline or _core.Run().deadline)


def rebuilt(node: ContingentPlanNode) -> ContingentPlanNode:
    """The same plan, without sharing, of the nodes of unified-planning."""
    result = ContingentPlanNode(node.action_instance)
    for observation, child in node.children:
        result.add_child(observation, rebuilt(child))
    return result


def test_actions_are_those_of_the_user():
    of = problem()
    node = exported([(1, 1, OPEN), (2, 2, OPEN), (3, 3, OPEN), (4, 4, OPEN), (5, GOAL, OPEN)], of).root_node
    for arity in range(1, 6):
        assert node.action_instance.action is of.action(f"act{arity}")
        assert [p.object() for p in node.action_instance.actual_parameters] == of.all_objects[:arity]
        assert [observation for observation, _ in node.children] == ([{}] if arity < 5 else [])
        node = node.children[0][1] if node.children else None


def test_children_are_keyed_by_the_value_of_the_observed_fluent():
    """Also if the action observes the negation. An outcome after which nothing is to do has no child."""
    of = problem()
    node = exported([(6, 1, 2), (0, GOAL, OPEN), (7, GOAL, 1)], of).root_node
    manager = of.environment.expression_manager
    link, (o1, o2, *_) = of.fluent("link"), of.all_objects
    assert [observation for observation, _ in node.children] == [
        {link(o2, o1): value} for value in (manager.FALSE(), manager.TRUE())
    ]
    [(observation, last)] = node.children[1][1].children
    assert observation == {link(o1, o2): manager.TRUE()}
    assert last is node.children[0][1]  # shared in the graph


def test_nodes_that_are_equal_but_not_shared_stay_apart():
    node = exported([(6, 1, 2), (7, 3, 4), (7, 5, 6), *[(0, GOAL, OPEN)] * 4]).root_node
    nodes = [node, *(n for _, n in node.children), *(n for _, child in node.children for _, n in child.children)]
    assert len({id(n) for n in nodes}) == 7


def test_the_empty_plan():
    of = problem()
    plan = exported([], of, root=GOAL)
    assert plan.root_node is None
    assert plan.environment is of.environment


def test_the_deadline_stops_the_export():
    run = _core.Run()
    run.deadline.start(0)
    with pytest.raises(_core.Interrupted):
        exported([(0, GOAL, OPEN)], deadline=run.deadline)


@pytest.mark.parametrize(
    "script",
    [
        "plan = exported(STEPS); limit_memory(0); del plan",
        "node = exported(STEPS).root_node.children[0][1]; limit_memory(0); del node",
        """
def check(checks=iter(STEPS[1:])):
    if next(checks, None) is None:
        limit_memory(0)
        raise MemoryError
try:
    exported(STEPS, deadline=Mock(check=check))
except MemoryError:
    pass
""",
    ],
    ids=["plan", "later node", "failed export"],
)
def test_a_long_plan_is_freed_without_memory_for_a_larger_stack(output_of, script):
    """Python may free a chain of objects recursively."""
    output_of(f"""
from unittest.mock import Mock
from python.test_plan import GOAL, OPEN, exported
STEPS = [*[(0, i, OPEN) for i in range(1, 4000)], (0, GOAL, OPEN)]
{script}
""")


def test_the_export_makes_no_function_per_node():
    if sys.version_info < (3, 12):
        pytest.skip("every comprehension is a function there")
    of, steps = problem(), [(6, 1, 2), (7, 2, 3), (7, 3, GOAL), (1, 4, OPEN), (0, GOAL, OPEN)]
    exported(steps, of)  # makes the expressions, whose number does not depend on that of the nodes
    makers = []

    def record(code: CodeType, offset: int) -> None:
        if opname[code.co_code[offset]] == "MAKE_FUNCTION":
            makers.append(code)

    monitoring, tool = sys.monitoring, sys.monitoring.PROFILER_ID
    monitoring.use_tool_id(tool, "test")
    monitoring.register_callback(tool, monitoring.events.INSTRUCTION, record)
    monitoring.set_events(tool, monitoring.events.INSTRUCTION)
    try:
        exported(steps, of)
    finally:
        monitoring.set_events(tool, 0)
        monitoring.free_tool_id(tool)
    assert sorted(code.co_name for code in makers) == ["_rows"]


STEPS = [(6, 1, 2), (0, 3, OPEN), (7, GOAL, 3), (1, GOAL, OPEN)]


@pytest.mark.parametrize(
    "other",
    [
        [(6, 1, 2), (0, 3, OPEN), (7, 3, GOAL), (1, GOAL, OPEN)],  # another outcome
        [(6, 1, 2), (0, 3, OPEN), (7, GOAL, 3), (2, GOAL, OPEN)],  # another action
        [(6, 1, 2), (0, 3, OPEN), (7, GOAL, GOAL), (1, GOAL, OPEN)],  # a branch that ends early
        [(7, 1, 2), (0, 3, OPEN), (7, GOAL, 3), (1, GOAL, OPEN)],  # another observation
        [(6, 1, 2), (0, 4, OPEN), (7, GOAL, 3), (1, GOAL, OPEN), (2, GOAL, OPEN)],  # another action on one of two ways
    ],
)
def test_plans_are_equal_if_they_do_the_same(other):
    of = problem()
    plan = exported(STEPS, of)
    numbered_backwards = exported([(1, GOAL, OPEN), (7, GOAL, 0), (0, 0, OPEN), (6, 2, 1)], of, root=3)
    without_sharing, with_sharing = (ContingentPlan(rebuilt(plan.root_node)) for _ in range(2))
    after_false, after_true = (child for _, child in with_sharing.root_node.children)
    after_true.children[:] = [(observation, after_false.children[0][1]) for observation, _ in after_true.children]
    for same in (exported(STEPS, of), numbered_backwards, without_sharing, with_sharing):
        assert plan == same
        assert same == plan
        assert hash(plan) == hash(same)
        assert str(plan) == str(same)
    different = exported(other, of)
    for unequal in (different, ContingentPlan(rebuilt(different.root_node))):
        assert (plan == unequal) is (unequal == plan) is False
        assert plan != unequal
    assert different != with_sharing
    assert plan.root_node != "a plan"


def test_plans_of_an_action_that_was_changed_in_between_are_equal():
    """Those of two actions that differ are not, even if both have the same name."""
    of = problem()
    before = of.clone()
    plan = exported(STEPS, of)
    assert plan == exported(STEPS, before)
    action = of.action("act0")
    assert isinstance(action, InstantaneousAction)
    action.add_effect(of.fluent("link")(of.object("o1"), of.object("o2")), True)
    assert plan == exported(STEPS, of)
    assert plan != exported(STEPS, before)
    assert all(instances(of)[number] in plan for number, *_ in STEPS)
    assert ActionInstance(before.action("act0")) not in plan


def test_a_plan_contains_an_action_with_its_arguments_in_their_order():
    of = problem()
    plan = exported([(7, GOAL, GOAL)], of)
    assert [action in plan for action in instances(of)] == [False] * 7 + [True]


def test_a_comparison_visits_no_more_nodes_than_it_has_to(monkeypatch):
    """unified-planning compares many nodes with each other when it prints a plan."""
    compare = Mock(side_effect=ActionInstance.is_semantically_equivalent)
    monkeypatch.setattr(ActionInstance, "is_semantically_equivalent", lambda *instances: compare(*instances))
    of = problem()
    plan = exported([(6, 1, 2), (1, 3, OPEN), (1, 3, OPEN), (0, GOAL, OPEN)], of)
    [(_, left), (_, right)] = plan.root_node.children
    assert left == right
    assert compare.call_count == 1  # both go on with the same node
    assert plan != exported([(6, 1, 1), (1, 2, OPEN), (2, GOAL, OPEN)], of)
    assert compare.call_count == 1  # none, although the first actions are the same


def test_equality_ignores_the_order_of_the_successors():
    node = exported(STEPS).root_node
    [(_, after_false), (_, after_true)] = node.children
    assert PlanNode(node.action_instance, {True: after_true, False: after_false}) == node


def test_a_second_child_for_the_same_observation_makes_a_difference():
    node = exported(STEPS).root_node
    other = rebuilt(node)
    other.add_child(*other.children[0])
    assert node != other


def test_actions_are_replaced_and_removed():
    of, other = problem(), problem()
    plan = exported(STEPS, of)
    replaced = plan.replace_action_instances(
        lambda a: (
            None
            if a.action.name == "act0"
            else ActionInstance(
                other.action(a.action.name), [other.object(p.object().name) for p in a.actual_parameters]
            )
        )
    )
    assert replaced == exported([(6, 2, 1), (7, GOAL, 2), (1, GOAL, OPEN)], other)
    assert replaced.root_node.children[0][1] is replaced.root_node.children[1][1].children[0][1]
    longer = exported([*STEPS, (2, 0, OPEN)], of, root=len(STEPS))
    assert longer.replace_action_instances(lambda a: None if a.action.name == "act2" else a) == plan
    for removed in ("look(o1, o2)", "look(o2, o1)", "act1(o1)"):  # it would be open what comes next
        with pytest.raises(UPUsageError, match=re.escape(removed)):
            plan.replace_action_instances(lambda a, name=removed: None if str(a) == name else a)
    assert plan == exported(STEPS, of)  # replacing makes a new plan


def test_an_action_may_get_other_arguments():
    """What a sensing action observes changes with them."""
    of = problem()
    plan = exported([(6, 1, 2), (2, 3, OPEN), (7, GOAL, 3), (2, GOAL, OPEN)], of)
    swapped = plan.replace_action_instances(lambda a: ActionInstance(a.action, a.actual_parameters[::-1]))
    assert str(swapped) == re.sub("o1|o2", lambda name: {"o1": "o2", "o2": "o1"}[name[0]], str(plan))


def test_a_finished_plan_cannot_be_changed():
    of = problem()
    plan = exported(STEPS, of)
    with pytest.raises(UPUsageError):
        plan.root_node.add_child({}, plan.root_node)
    plan.root_node.children[0][0].clear()
    plan.root_node.children.clear()
    successors: dict[bool | None, PlanNode] = {None: plan.root_node}
    node = PlanNode(ActionInstance(of.action("act0")), successors)
    successors.clear()
    assert plan.root_node.action_instance in node
    assert ContingentPlan(rebuilt(plan.root_node)) == exported(STEPS, of)


@pytest.mark.parametrize(
    "steps",
    [
        [(6 + i % 2, i + 1, min(i + 2, 600)) for i in range(600)],  # more than 2**400 executions
        [(1 + i % 5, i + 1, OPEN) for i in range(20000)],
    ],
    ids=["branching", "long"],
)
def test_large_plans(steps):
    of = problem()
    steps = [*steps, (0, GOAL, OPEN)]
    plan = exported(steps, of)
    assert str(plan).count("->") == sum(after >= 0 for _, *successors in steps for after in successors)
    assert plan == exported(steps, of)
    assert plan != exported([*steps[:-1], (5, GOAL, OPEN)], of)
    assert ActionInstance(of.action("act0")) in plan
    assert ActionInstance(of.action("act1"), [of.object("o2")]) not in plan
    assert of.action("act0") not in plan
    assert plan.replace_action_instances(lambda a: a) == plan
    copy = of.normalize_plan(pickle.loads(pickle.dumps(plan)))
    assert copy == plan
    assert str(copy) == str(plan)
    assert hash(copy) == hash(plan)
