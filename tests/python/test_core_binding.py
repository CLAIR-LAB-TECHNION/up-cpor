# SPDX-License-Identifier: GPL-3.0-or-later
"""The extension module: building problems, checking what crosses the binding, implementing interfaces in Python."""

import gc
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

import pytest

from up_cpor import _core
from up_cpor._core import ClassicalPlanner, ClassicalResult, ClassicalTask, Formula, Literal, LiteralSet, Problem, State

Outcome = ClassicalResult.Outcome
P, Q, R = (Literal(fact, True) for fact in range(3))
AND2, OR2 = _core.conjunction_token(2), _core.disjunction_token(2)
TRUE = [_core.conjunction_token(0)]


@pytest.mark.skipif("site-packages" in _core.__file__, reason="a wheel has no test components")
def test_a_build_for_development_has_the_test_components():
    """Without them, the tests that need them are skipped."""
    assert hasattr(_core, "testing")


def problem() -> Problem:
    result = Problem(["p", "q", "r"])
    result.set_known(P)
    result.set_known(~R)
    result.add_constraint([P.code, Q.code, OR2])
    result.add_constraint([Q.code])
    result.add_oneof([Q, ~P])
    result.add_oneof([R, P])
    result.add_action("a", [P.code], [(TRUE, Q), ([Q.code], ~P)])
    result.add_sensing_action("look", [(~R).code], 1)
    result.set_goal([P.code, Q.code, _core.NOT, AND2])
    return result


def test_problem_round_trip():
    pr = problem()
    act, look = pr.actions
    assert (act.name, act.observed, look.observed) == ("a", None, 1)
    assert [pr.postfix(action.precondition) for action in (act, look)] == [[P.code], [(~R).code]]
    assert [(w.fact, pr.postfix(w.add_condition), pr.postfix(w.delete_condition)) for w in act.writes] == [
        (0, [_core.disjunction_token(0)], [Q.code]),
        (1, TRUE, [_core.disjunction_token(0)]),
    ]
    assert pr.postfix(pr.goal) == [P.code, (~Q).code, AND2]
    assert [pr.postfix(f) for f in pr.constraints] == [[P.code, Q.code, OR2], [Q.code]]
    assert pr.oneofs == [[Q, ~P], [R, P]]
    assert repr(pr.oneofs[0]) == "[Literal(1, True), Literal(0, False)]"
    assert pr.known.literals() == [P, ~R]
    assert [pr.is_hidden(fact) for fact in range(3)] == [False, True, False]
    assert pr.progress(0, State([True, True, False])) == State([False, True, False])
    assert pr.holds(pr.goal, State([True, False, False]))


def test_task_and_result_round_trip():
    effect = ClassicalTask.Effect(condition=[0], add=[1], delete=[2])
    operator = ClassicalTask.Operator(precondition=[3], effects=[effect, effect])
    task = ClassicalTask(facts=5, initial=[4], goal=[1, 2], operators=[operator])
    assert (task.facts, task.initial, task.goal) == (5, [4], [1, 2])
    assert [op.precondition for op in task.operators] == [[3]]
    assert [(e.condition, e.add, e.delete) for e in task.operators[0].effects] == [([0], [1], [2])] * 2
    result = ClassicalResult(Outcome.CUT_OFF)
    assert (result.outcome, result.plan, result.reason) == (Outcome.CUT_OFF, [], "")


def test_worlds_are_equal_if_both_states_are():
    first, second = State([True]), State([False])
    assert _core.World(first, second) == _core.World(first, second)
    assert _core.World(first, second) != _core.World(second, second)
    assert _core.World(first, second) != _core.World(first, first)


def larger_problem() -> Problem:
    result = Problem(["p", "q", "r", "s"])
    result.set_goal([P.code, Q.code, AND2, Literal(3, True).code, OR2])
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
        lambda pr: pr.set_known(Literal(3, True)),
        lambda pr: pr.add_oneof([P, Literal(3, True), Q]),
        lambda pr: pr.add_sensing_action("s", TRUE, 3),
        lambda pr: pr.add_sensing_action("s", TRUE, -1),
        lambda pr: pr.add_action("a", TRUE, [(TRUE, P), (TRUE, Literal(3, True)), (TRUE, Q)]),
        lambda pr: pr.is_hidden(3),
        lambda pr: State([True])[1],
        lambda pr: State([True])[-1],
        lambda pr: LiteralSet(1, [Literal(1, True)]),
        lambda pr: Literal(1, True) in LiteralSet(1, []),
        lambda pr: pr.action(2),
        lambda pr: pr.action(-1),
        lambda pr: pr.progress(2, State([True, True, True])),
        lambda pr: pr.progress(-1, State([True, True, True])),
        lambda pr: pr.progress(0, State([])),
        lambda pr: pr.holds(pr.goal, State([True])),
        lambda pr: Problem([]).text(larger_problem().goal),
        lambda pr: belief().world([Literal(3, True)]),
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


@pytest.mark.parametrize("formula", [[], [AND2], [P.code, Q.code]])
@pytest.mark.parametrize(
    "use",
    [
        lambda pr, f: pr.set_goal(f),
        lambda pr, f: pr.add_constraint(f),
        lambda pr, f: pr.add_action("a", f, []),
        lambda pr, f: pr.add_action("a", TRUE, [(TRUE, P), (f, Q)]),
        lambda pr, f: pr.add_sensing_action("a", f, 0),
    ],
)
def test_malformed_formulas_are_rejected(use, formula):
    with pytest.raises(ValueError, match=r"operand|formula"):
        use(problem(), formula)


class OnePlan(ClassicalPlanner):
    def solve(self, task, deadline):
        deadline.check()
        return ClassicalResult(Outcome.PLAN, plan=[len(task.operators)])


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
            return ClassicalResult(outcomes.pop(0))

    pr, planner, run = problem(), Keeping(), _core.Run()
    online = _core.OnlinePlanner(pr, planner, _core.RandomSampler(pr), 1, run)
    session = _core.SdrSession(online, _core.RegressionBelief(pr, run))
    assert session.given is None
    outcomes = [Outcome.CUT_OFF, Outcome.EXHAUSTED]
    for outcome in outcomes.copy():
        with pytest.raises(_core.PlanningFailure) as failure:
            session.next_action()
        assert failure.value.outcome == outcome
    run.deadline.start(0.0)
    planner.deadline.check()  # its own, so it can outlive the run
    assert planner.task.goal


def test_a_run_reports_its_deadline():
    run = _core.Run(seed=3)
    run.deadline.start(0.0)
    with pytest.raises(_core.Interrupted):
        run.deadline.check()
    run.deadline.start(1000.0)
    assert 0 <= run.deadline.elapsed() < 500 < run.deadline.remaining() <= 1000
    assert run.counts == {} and run.seconds == {}


def test_exceptions_can_be_caught_as_those_of_python():
    assert issubclass(_core.Interrupted, RuntimeError)
    assert issubclass(_core.UnsupportedProblem, ValueError)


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
    pr.add_action("impossible", [P.code, (~P).code, AND2], [])  # has no operator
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
    assert translation.actions_of([0, 1]) == [1, 2]
    with pytest.raises(IndexError):
        translation.actions_of([2])
    with pytest.raises(ValueError, match="world"):
        _core.KnowledgeTranslation(form, [], deadline)


@pytest.mark.skipif(not hasattr(_core, "testing"), reason="the core was built without the test components")
def test_other_threads_can_run_during_every_long_call():
    run = _core.testing.open_run()
    run.deadline.start(60)

    def is_open(call, *arguments):
        looks = run.counts.get("looks", 0)
        result = call(*arguments)  # fails if other threads have to wait when it looks at the time limit
        assert run.counts["looks"] > looks
        return result

    pr = Problem(["p", "done"])
    pr.set_known(~Q)
    pr.add_sensing_action("look", TRUE, 0)
    pr.add_action("fix", [(~P).code], [(TRUE, P)])
    pr.add_action("finish", [P.code], [(TRUE, Q)])
    pr.set_goal([Q.code])
    belief, sampler, classical = _core.RegressionBelief(pr, run), _core.RandomSampler(pr), _core.testing.BfsPlanner(100)
    is_open(belief.consistent)
    is_open(belief.entails, Formula(P))
    is_open(belief.world, [P])
    is_open(belief.witness, Formula(P))
    is_open(is_open(belief.observe, P).apply, 2)
    worlds = is_open(sampler.sample, belief, 2, run)
    form = is_open(_core.ConjunctiveForm, pr, run.deadline)
    translation = is_open(_core.KnowledgeTranslation, form, worlds, run.deadline)
    is_open(classical.solve, translation.task, run.deadline)
    online = is_open(_core.OnlinePlanner, pr, classical, sampler, 2, run)
    session = is_open(_core.SdrSession, online, _core.RegressionBelief(pr, run))
    is_open(session.next_action)
    is_open(session.update, False)
    is_open(is_open(_core.CporPlanner, online, _core.RegressionBelief(pr, run)).solve)


def test_other_threads_run_while_a_planner_is_made():
    """That would take long, so a time limit ends it: the goal is a chain of implications, followed one after the other.
    Python itself does not take turns here. So if the other thread has had one, it was while the planner was made."""
    facts = range(20_000)
    pr = Problem([str(fact) for fact in facts])
    links = [t for fact in facts[1:] for t in (Literal(fact - 1, False).code, Literal(fact, True).code, OR2)]
    pr.set_goal([P.code, *links, _core.conjunction_token(len(facts))])
    classical_planner, sampler, run = OnePlan(), _core.RandomSampler(pr), _core.Run()
    may_begin, had_turn = threading.Event(), threading.Event()

    def take_turn() -> None:
        may_begin.wait()
        had_turn.set()

    interval = sys.getswitchinterval()
    sys.setswitchinterval(1000)
    try:
        with ThreadPoolExecutor(1) as pool:
            pool.submit(take_turn)
            may_begin.set()
            for seconds in (0.1, 1, 10):  # a busy machine may need more
                if not had_turn.is_set():
                    run.deadline.start(seconds)
                    with pytest.raises(_core.Interrupted):
                        _core.OnlinePlanner(pr, classical_planner, sampler, 2, run)
            assert had_turn.is_set()
    finally:
        sys.setswitchinterval(interval)
