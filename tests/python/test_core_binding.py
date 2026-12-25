# SPDX-License-Identifier: GPL-3.0-or-later
"""The extension module: building problems, checking what crosses the binding, implementing interfaces in Python."""

import gc

import pytest

from up_cpor import _core
from up_cpor._core import ClassicalPlanner, ClassicalResult, ClassicalTask, Formula, Literal, LiteralSet, Problem, State

P, Q = Literal(0, True), Literal(1, True)
AND2, OR2 = _core.conjunction_token(2), _core.disjunction_token(2)
TRUE = [_core.conjunction_token(0)]


def problem() -> Problem:
    result = Problem(["p", "q"])
    result.set_known(P)
    result.add_constraint([P.code, Q.code, OR2])
    result.add_oneof([Q, ~P])
    result.add_action("a", [P.code], [(TRUE, Q), ([Q.code], ~P)])
    result.add_sensing_action("look", TRUE, 1)
    result.set_goal([P.code, Q.code, _core.NOT, AND2])
    return result


def test_problem_round_trip():
    pr = problem()
    act, look = pr.actions
    assert (act.name, act.observed, look.observed) == ("a", None, 1)
    assert [(w.fact, pr.postfix(w.add_condition), pr.postfix(w.delete_condition)) for w in act.writes] == [
        (0, [_core.disjunction_token(0)], [Q.code]),
        (1, TRUE, [_core.disjunction_token(0)]),
    ]
    assert pr.postfix(pr.goal) == [P.code, (~Q).code, AND2]
    assert [pr.postfix(f) for f in pr.constraints] == [[P.code, Q.code, OR2]]
    assert pr.oneofs == [[Q, ~P]]
    assert repr(pr.oneofs) == "[[Literal(1, True), Literal(0, False)]]"
    assert (pr.is_hidden(0), pr.is_hidden(1)) == (False, True)
    assert pr.progress(0, State([True, True])) == State([False, True])
    assert pr.holds(pr.goal, State([True, False]))


@pytest.mark.parametrize(
    "call",
    [
        lambda pr: pr.set_known(Literal(2, True)),
        lambda pr: pr.add_oneof([Literal(2, True)]),
        lambda pr: pr.add_sensing_action("s", TRUE, 2),
        lambda pr: pr.add_action("a", TRUE, [(TRUE, Literal(-1, True))]),
        lambda pr: pr.is_hidden(2),
        lambda pr: State([True])[1],
        lambda pr: LiteralSet(1, [Literal(1, True)]),
        lambda pr: Literal(1, True) in LiteralSet(1, []),
        lambda pr: pr.progress(2, State([True, True])),
    ],
)
def test_facts_and_actions_are_checked(call):
    with pytest.raises(IndexError):
        call(problem())


def test_malformed_formulas_are_rejected():
    with pytest.raises(ValueError, match="operand"):
        problem().set_goal([AND2])


class OnePlan(ClassicalPlanner):
    def solve(self, task, deadline):
        deadline.check()
        return ClassicalResult(ClassicalResult.Outcome.PLAN, plan=[len(task.operators)])


class Anything(_core.Belief):
    """A belief of its own kind after every step."""

    def __init__(self, steps=0):
        super().__init__()
        self.steps = steps

    def entails(self, formula, assuming=()):
        return self.steps > 0

    def apply(self, action):
        return Anything(self.steps + 1)


def test_python_classes_implement_the_interfaces():
    task = ClassicalTask(1, [], [0], [ClassicalTask.Operator([], [ClassicalTask.Effect([], [0], [])])])
    result = ClassicalPlanner.solve(OnePlan(), task, _core.Run().deadline)
    assert result.plan == [1]
    belief = _core.Belief.apply(Anything(), 0)
    gc.collect()
    assert _core.Belief.entails(belief, Formula(P))


def test_a_run_reports_its_deadline():
    run = _core.Run(seed=3)
    run.deadline.start(0.0)
    with pytest.raises(_core.Interrupted):
        run.deadline.check()
    assert run.counts == {} and run.seconds == {}


def test_reading_a_problem_without_memory(output_of):
    script = """
from up_cpor._core import Literal, Problem, conjunction_token
problem = Problem(["p"])
for _ in range(2000):
    problem.add_action("a", [conjunction_token(0)], [([conjunction_token(0)], Literal(0, True))])
limit_memory(2**22)
for _ in range(20):
    parts = []
    try:
        while True:
            parts.append(problem.actions)
    except MemoryError:
        print("MemoryError")
"""
    assert output_of(script) == "MemoryError\n" * 20


def test_translation_to_a_classical_task():
    pr = Problem(["p", "goal"])
    pr.add_sensing_action("look", TRUE, 0)
    pr.add_action("a", [P.code], [(TRUE, Q)])
    pr.set_goal([Q.code])
    deadline = _core.Run().deadline
    form = _core.ConjunctiveForm(pr, deadline)
    worlds = [_core.World(state, state) for state in (State([True, False]), State([False, False]))]
    translation = _core.KnowledgeTranslation(form, worlds, deadline)
    task = translation.task
    look, act = task.operators
    assert (task.initial, look.precondition) == ([], [])
    assert act.precondition == [look.effects[0].add[0]]
    assert task.goal == act.effects[0].add
    assert translation.actions_of([0, 1]) == [0, 1]
    with pytest.raises(IndexError):
        translation.actions_of([2])
    with pytest.raises(ValueError, match="world"):
        _core.KnowledgeTranslation(form, [], deadline)
