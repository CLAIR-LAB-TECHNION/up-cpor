# SPDX-License-Identifier: GPL-3.0-or-later
"""The extension module: building problems, checking what crosses the binding, implementing interfaces in Python."""

import gc
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import pytest

from up_cpor import _core
from up_cpor._core import ClassicalPlanner, ClassicalResult, ClassicalTask, Formula, Literal, LiteralSet, Problem, State

P, Q = Literal(0, True), Literal(1, True)
AND2, OR2 = _core.conjunction_token(2), _core.disjunction_token(2)
TRUE = [_core.conjunction_token(0)]


@pytest.mark.skipif("site-packages" in _core.__file__, reason="a wheel has no test components")
def test_a_build_for_development_has_the_test_components():
    """Without them, the tests that need them are skipped."""
    assert hasattr(_core, "testing")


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


def larger_problem() -> Problem:
    result = Problem(["p", "q", "r"])
    result.set_goal([P.code, Q.code, AND2, Literal(2, True).code, OR2])
    return result


def belief() -> _core.Belief:
    return _core.RegressionBelief(problem(), _core.Run())


def plan_of_no_node() -> _core.CporPlanner:
    empty, run = Problem([]), _core.Run()
    online = _core.OnlinePlanner(empty, OnePlan(), _core.RandomSampler(empty), 1, run)
    planner = _core.CporPlanner(online, _core.RegressionBelief(empty, run))
    planner.solve()
    return planner


@pytest.mark.parametrize(
    "call",
    [
        lambda pr: pr.set_known(Literal(2, True)),
        lambda pr: pr.add_oneof([Literal(2, True)]),
        lambda pr: pr.add_sensing_action("s", TRUE, 2),
        lambda pr: pr.add_sensing_action("s", TRUE, -1),
        lambda pr: pr.add_action("a", TRUE, [(TRUE, Literal(2, True))]),
        lambda pr: pr.is_hidden(2),
        lambda pr: State([True])[1],
        lambda pr: LiteralSet(1, [Literal(1, True)]),
        lambda pr: Literal(1, True) in LiteralSet(1, []),
        lambda pr: pr.progress(2, State([True, True])),
        lambda pr: pr.progress(0, State([])),
        lambda pr: pr.holds(pr.goal, State([True])),
        lambda pr: Problem([]).text(larger_problem().goal),
        lambda pr: belief().world([Literal(2, True)]),
        lambda pr: belief().world([], [State([True])]),
        lambda pr: plan_of_no_node().requirements(-1),
    ],
)
def test_arguments_that_do_not_fit_are_rejected(call):
    with pytest.raises(IndexError):
        call(problem())


@pytest.mark.parametrize(
    "make, missing",
    [
        *((_core.OnlinePlanner, part) for part in ("problem", "classical_planner", "sampler", "run")),
        *((_core.RegressionBelief, part) for part in ("problem", "run")),
        *((planner, "belief") for planner in (_core.CporPlanner, _core.SdrSession)),
    ],
)
def test_planners_and_beliefs_need_all_their_parts(make, missing):
    pr, run = problem(), _core.Run()
    parts = {"problem": pr, "run": run}
    if make is _core.OnlinePlanner:
        parts |= {"classical_planner": OnePlan(), "sampler": _core.RandomSampler(pr), "sample_size": 1}
    elif make is not _core.RegressionBelief:
        online = _core.OnlinePlanner(pr, OnePlan(), _core.RandomSampler(pr), 1, run)
        parts = {"planner": online, "belief": _core.RegressionBelief(pr, run)}
    make(**parts)
    with pytest.raises(TypeError):
        make(**parts | {missing: None})


@pytest.mark.parametrize("fact", [-1, 2**30])
def test_a_literal_has_a_number(fact):
    with pytest.raises(ValueError, match="31 bits"):
        Literal(fact, True)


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


def test_a_planner_may_keep_what_it_gets():
    class Keeping(ClassicalPlanner):
        def solve(self, task, deadline):
            self.task, self.deadline = task, deadline
            return ClassicalResult(ClassicalResult.Outcome.CUT_OFF)

    pr, planner, run = problem(), Keeping(), _core.Run()
    online = _core.OnlinePlanner(pr, planner, _core.RandomSampler(pr), 1, run)
    session = _core.SdrSession(online, _core.RegressionBelief(pr, run))
    with pytest.raises(_core.PlanningFailure):
        session.next_action()
    run.deadline.start(0.0)
    planner.deadline.check()  # its own, so it can outlive the run
    assert planner.task.goal


def test_a_run_reports_its_deadline():
    run = _core.Run(seed=3)
    run.deadline.start(0.0)
    with pytest.raises(_core.Interrupted):
        run.deadline.check()
    assert run.counts == {} and run.seconds == {}


def test_a_run_has_one_use_at_a_time():
    run = _core.Run()
    run.use()  # ends here, because nobody has it
    first = run.use()
    with first:
        for call in (run.use, lambda: run.counts, lambda: run.seconds):
            with pytest.raises(RuntimeError, match="another call"):
                call()
    with run.use():
        del first  # has ended already, so this does not end the other one
        with pytest.raises(RuntimeError, match="another call"):
            run.use()
    assert run.counts == run.seconds == {}


def test_python_gets_copies_of_members():
    pr = problem()
    first, second = pr.actions, pr.actions
    assert first[0] is not second[0]
    assert first[0].writes[0] is not first[0].writes[0]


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


def test_other_threads_run_while_a_planner_is_made():
    """That would take seconds: the goal is a long chain of implications, followed one after the other. The time limit
    ends it."""
    facts = range(10_000)
    pr = Problem([str(fact) for fact in facts])
    links = [t for fact in facts[1:] for t in (Literal(fact - 1, False).code, Literal(fact, True).code, OR2)]
    pr.set_goal([P.code, *links, _core.conjunction_token(len(facts))])
    run, sampler, has_begun = _core.Run(), _core.RandomSampler(pr), threading.Event()

    def make() -> None:
        run.deadline.start(0.3)
        has_begun.set()
        _core.OnlinePlanner(pr, OnePlan(), sampler, 2, run)

    turns = 0
    with ThreadPoolExecutor(1) as pool:
        planner = pool.submit(make)
        has_begun.wait()
        while not planner.done():
            time.sleep(0.001)
            turns += 1
    with pytest.raises(_core.Interrupted):
        planner.result()
    assert turns > 20  # a few, if they had to wait
