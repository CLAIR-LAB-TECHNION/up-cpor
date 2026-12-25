# SPDX-License-Identifier: GPL-3.0-or-later
"""The checking wrappers around components that are written in Python."""

import pytest

from oracles import testing
from oracles.bmc_belief import BmcBelief
from up_cpor._core import ClassicalPlanner, ClassicalResult, ClassicalTask, Formula, Literal, Problem, Run


def test_a_belief_in_python_is_checked():
    p = Literal(0, True)
    problem = Problem(["p"])
    exact = testing.ExplicitBelief(problem, 2, Run())
    bmc = BmcBelief.before_any_action(problem, Run())
    belief = testing.CheckedBelief(problem, bmc, exact).observe(p)
    assert belief.entails(Formula(p))
    assert p in belief.known()
    assert belief.witness(Formula(~p)) == exact.worlds[1]
    with pytest.raises(RuntimeError, match="but should be"):
        testing.CheckedBelief(problem, bmc, exact.observe(p)).entails(Formula(p))


class NoPlan(ClassicalPlanner):
    def solve(self, task, deadline):
        return ClassicalResult(ClassicalResult.Outcome.EXHAUSTED)


def test_a_classical_planner_in_python_is_checked():
    task = ClassicalTask(1, [], [0], [ClassicalTask.Operator([], [ClassicalTask.Effect([], [0], [])])])
    search = testing.BfsPlanner(max_states=10)
    deadline = Run().deadline
    assert testing.CheckedPlanner(search, NoPlan()).solve(task, deadline).plan == [0]
    with pytest.raises(RuntimeError, match="the oracle found the plan 0"):
        testing.CheckedPlanner(NoPlan(), search).solve(task, deadline)
