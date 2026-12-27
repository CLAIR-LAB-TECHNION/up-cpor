# SPDX-License-Identifier: GPL-3.0-or-later
"""The simulated environment on benchmark problems whose initial state is given, and on random problems."""

import random
from typing import Any

import pytest
from unified_planning.engines import UPSequentialSimulator
from unified_planning.exceptions import UPUsageError
from unified_planning.model.contingent import SensingAction
from unified_planning.model.fluent import get_all_fluent_exp
from unified_planning.model.walkers import StateEvaluator
from unified_planning.plans import ActionInstance

from end_to_end.executions import load
from end_to_end.random_problems import solvable_problem
from up_cpor.grounding import ground
from up_cpor.simulator import SDRSimulator

EXECUTIONS = [
    (
        "localize5",
        ["at(p1-5)"],
        "checking; sense-up F; sense-down T; sense-left F; sense-right T; move-right; checking",
    ),
    *[
        (
            "wumpus05",
            [f"wumpus-at({wumpus})"],
            "smell_wumpus p1-1 F; feel-breeze p1-1 F; move p1-1 p1-2; feel-breeze p1-2 F; move p1-2 p2-2;"
            "smell_wumpus p2-2 T",
        )
        for wumpus in ("p2-3", "p3-2")
    ],
    ("unix1", ["file-in-dir(my-file, sub11)"], "cd-down root sub1; cd-down sub1 sub11; ls sub11 my-file T"),
    ("blocks2", ["on(b2, b1)"], "senseclear b1 F; senseon b2 b1 T; senseontable b2 F"),
    ("blocks3", ["on(b2, b3)"], "senseclear b3 F; senseclear b2 T; senseon b3 b2 F"),
    ("blocks7", ["on(b7, b4)", "on(b6, b1)", "on(b2, b5)"], "senseon b7 b4 T; senseon b6 b1 T; senseclear b5 F"),
    (
        "colorballs2-2",
        ["obj-at(o1, p1-1)", "obj-at(o2, p2-2)"],
        "observe-ball p1-1 o1 T; move p1-1 p1-2; observe-ball p1-2 o2 F",
    ),
    ("doors5", ["opened(p2-5)"], "sense-door p1-3 p1-2 T; sense-door p1-3 p2-3 F"),
    ("doors15", ["opened(p2-14)"], "sense-door p1-8 p1-7 T; sense-door p1-8 p2-8 F"),
]


@pytest.mark.parametrize(("name", "holding", "script"), EXECUTIONS)
def test_executions(name, holding, script):
    """An action is given with its arguments and, if it observes something, with the value."""
    problem = load(name)
    fluents = {str(fluent): fluent for fluent in ground(problem).fluents}
    simulator = SDRSimulator(problem, world={fluents[fluent]: True for fluent in holding})
    assert simulator.is_goal_reached() is False
    for step in script.split(";"):
        action, *words = step.split()
        value = words.pop() if words and words[-1] in ("T", "F") else None
        instance = ActionInstance(problem.action(action), [problem.object(word) for word in words])
        observed = [str(value) for value in simulator.apply(instance).values()]
        assert observed == ([] if value is None else [{"T": "true", "F": "false"}[value]])


def test_a_goal_that_holds_initially():
    problem = load("localize5")
    at = {str(fluent): fluent for fluent in ground(problem).fluents}["at(p5-5)"]
    assert SDRSimulator(problem, world={at: True}).is_goal_reached() is True


@pytest.mark.filterwarnings("ignore:We cannot establish", "ignore:The Grounder used")
@pytest.mark.parametrize("seed", range(20))
def test_random_actions_do_what_they_do_in_unified_planning(seed):
    """The initial state satisfies the constraints, and both agree on what is applicable, on every value and on the
    goal. What the simulator does not list never changes."""
    rng = random.Random(seed)
    problem = solvable_problem(seed)
    simulator = SDRSimulator(problem, seed)
    for fluent, value in simulator.state.items():
        problem.set_initial_value(fluent, value)
    reference = UPSequentialSimulator(problem, error_on_failed_checks=False)
    initial = state = reference.get_initial_state()
    others = [f for fluent in problem.fluents for f in get_all_fluent_exp(problem, fluent) if f not in simulator.state]
    evaluator = StateEvaluator(problem)

    def number_holding(formulas):
        return sum(evaluator.evaluate(formula, state).is_true() for formula in formulas)

    assert all(number_holding(members) >= 1 for members in problem.or_constraints)
    assert all(number_holding(members) == 1 for members in problem.oneof_constraints)
    for _ in range(40):
        action = rng.choice(problem.actions)
        instance = action(*(rng.choice([*problem.objects(parameter.type)]) for parameter in action.parameters))
        if reference.is_applicable(state, instance):
            state = reference.apply_unsafe(state, instance)
            observation = {}
            if isinstance(action, SensingAction):
                [observed] = action.observed_fluents
                values: Any = dict(zip(action.parameters, instance.actual_parameters, strict=True))
                fluent = (observed.arg(0) if observed.is_not() else observed).substitute(values)
                observation[fluent] = state.get_value(fluent)
            assert simulator.apply(instance) == observation
            assert all(state.get_value(fluent).is_true() == value for fluent, value in simulator.state.items())
            assert all(state.get_value(fluent) == initial.get_value(fluent) for fluent in others)
        else:
            with pytest.raises(UPUsageError, match="not an applicable action"):
                simulator.apply(instance)
        assert simulator.is_goal_reached() == reference.is_goal(state)
