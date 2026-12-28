# SPDX-License-Identifier: GPL-3.0-or-later
"""WrappedPlanner: what it asks an engine and how it reads the answer."""

import logging
from fractions import Fraction
from itertools import compress, product
from random import Random
from unittest.mock import Mock

import pytest
from unified_planning.engines import Engine, PlanGenerationResult
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.engines.compilers import CompilersPipeline, Grounder
from unified_planning.engines.mixins import OneshotPlannerMixin
from unified_planning.engines.oversubscription_planner import OversubscriptionPlanner
from unified_planning.engines.results import LogLevel, LogMessage
from unified_planning.environment import Environment, get_environment
from unified_planning.model import Fluent, FNode, Problem, ProblemKind
from unified_planning.model.problem_kind import classical_kind
from unified_planning.plans import (
    ActionInstance,
    ContingentPlan,
    ContingentPlanNode,
    PartialOrderPlan,
    SequentialPlan,
    TimeTriggeredPlan,
)

from up_cpor import wrapped_planner
from up_cpor._core import ClassicalPlanner, ClassicalResult, ClassicalTask, Run, State
from up_cpor.wrapped_planner import WrappedPlanner, can_wrap

Outcome = ClassicalResult.Outcome
CLASSICAL = {*classical_kind.features, "CONDITIONAL_EFFECTS"}


def engine_class(features, answer=None):
    """A oneshot planner that supports `features` and returns what `answer` makes of the problem and the timeout."""

    class Fake(Engine, OneshotPlannerMixin):
        name = "fake"

        def __init__(self):
            Engine.__init__(self)
            OneshotPlannerMixin.__init__(self)

        @staticmethod
        def supported_kind():
            return ProblemKind(features, version=classical_kind.version)

        @staticmethod
        def supports(problem_kind):
            return problem_kind <= Fake.supported_kind()

        def _solve(self, problem, heuristic=None, timeout=None, output_stream=None):
            return answer(problem, timeout)

    return Fake


def operator(precondition, *effects):
    """The effects are given as their condition and the facts that they add and delete."""
    return ClassicalTask.Operator(precondition, [ClassicalTask.Effect(*effect) for effect in effects])


def engine_of(module):
    """Derived from an engine that is defined in the module."""
    return type("Derived", (type("Base", (engine_class(CLASSICAL),), {"__module__": module}),), {})


ONE_STEP = ClassicalTask(2, [0], [1], [operator([0], ([], [], [])), operator([0], ([], [1], []))])
NEGATIVE = ClassicalTask(3, [0], [2], [operator([], ([0], [2], []), ([1], [], [2]))])  # needs a negative condition


def solve(answer, task=ONE_STEP, features=CLASSICAL, run=None, environment=None):
    """The answer of the wrapped engine, as the core gets it."""
    planner = WrappedPlanner(engine_class(features, answer)(), environment or get_environment())
    return ClassicalPlanner.solve(planner, task, (run or Run()).deadline)


def result(status, plan=None, logged=()):
    return PlanGenerationResult(
        status, plan, "fake", log_messages=[LogMessage(LogLevel.INFO, message) for message in logged]
    )


def steps(problem):
    return [ActionInstance(action) for action in problem.actions]


@pytest.mark.parametrize(
    ("engine", "accepted"),
    [
        (engine_class({"ACTION_BASED", "FLAT_TYPING"}), True),
        (engine_class({"ACTION_BASED"}), False),
        (engine_class({*CLASSICAL, "CONTINGENT"}), True),
        (OversubscriptionPlanner[engine_class(CLASSICAL)], True),
        (engine_of("up_cpor.other"), False),
        (OversubscriptionPlanner[engine_of("up_cpor.other")], False),
        (engine_of("up_cpor_other"), True),
        (Grounder, False),
    ],
)
def test_which_engines_can_be_wrapped(engine, accepted):
    assert can_wrap(engine) == accepted


# A task and what the engine does not support.
MODES = {
    "as it is": (ONE_STEP, set[str]()),
    "compiled": (NEGATIVE, {"NEGATIVE_CONDITIONS"}),
    "an action for each case": (NEGATIVE, {"CONDITIONAL_EFFECTS"}),
    "an action for each case, compiled": (NEGATIVE, {"CONDITIONAL_EFFECTS", "NEGATIVE_CONDITIONS"}),
}
OUTCOMES = {
    Status.SOLVED_SATISFICING: Outcome.PLAN,
    Status.SOLVED_OPTIMALLY: Outcome.PLAN,
    Status.UNSOLVABLE_PROVEN: Outcome.EXHAUSTED,
    Status.UNSOLVABLE_INCOMPLETELY: Outcome.CUT_OFF,
    Status.TIMEOUT: Outcome.CUT_OFF,
    Status.MEMOUT: Outcome.OUT_OF_MEMORY,
    Status.UNSUPPORTED_PROBLEM: Outcome.UNSUPPORTED,
    Status.INTERNAL_ERROR: Outcome.INTERNAL_ERROR,
    Status.INTERMEDIATE: Outcome.INTERNAL_ERROR,
}


@pytest.mark.parametrize("is_late", [False, True], ids=["in time", "at the deadline"])
@pytest.mark.parametrize("status", Status)
@pytest.mark.parametrize(("task", "lacking"), MODES.values(), ids=MODES)
def test_every_answer(task, lacking, status, is_late):
    """What the engine has found counts, also if the deadline passes just then."""
    run = Run()

    def answer(problem, timeout):
        if is_late:
            run.deadline.start(0.0)
        plan = search(problem, timeout).plan if OUTCOMES[status] == Outcome.PLAN else None
        return result(status, plan, ["searching\nno luck\n", " "])

    given = solve(answer, task, CLASSICAL - lacking, run)
    if status == Status.TIMEOUT and is_late:
        assert (given.outcome, given.reason) == (Outcome.INTERRUPTED, "the time limit was reached")
    elif OUTCOMES[status] == Outcome.PLAN:
        assert (given.outcome, given.plan) == (Outcome.PLAN, [1 if task is ONE_STEP else 0])
    else:
        assert (given.outcome, given.reason) == (OUTCOMES[status], f"fake: {status.name}: no luck")


@pytest.mark.parametrize("plan", [SequentialPlan, lambda actions: PartialOrderPlan({action: [] for action in actions})])
def test_a_plan_names_the_operators(plan):
    """The operator without effects is not part of the problem. The other one is in the plan twice."""
    answer = solve(lambda problem, _: result(Status.SOLVED_SATISFICING, plan([*steps(problem), *steps(problem)])))
    assert (answer.outcome, answer.plan) == (Outcome.PLAN, [1, 1])


@pytest.mark.parametrize(
    "plan",
    [
        lambda actions: TimeTriggeredPlan([(Fraction(0), action, None) for action in actions]),
        lambda actions: ContingentPlan(ContingentPlanNode(actions[0])),
    ],
)
def test_a_plan_that_is_not_sequential(plan):
    answer = solve(lambda problem, _: result(Status.SOLVED_SATISFICING, plan(steps(problem))))
    assert answer.outcome == Outcome.INTERNAL_ERROR
    assert answer.reason.startswith("fake raised UPUsageError: ")


# What is called in a solve, one after another.
PLACES = {
    "export": (Problem, "add_action"),
    "compilers": (CompilersPipeline, "compile"),
    "engine": (OneshotPlannerMixin, "solve"),
    "plan": (SequentialPlan, "convert_to"),
}


@pytest.mark.parametrize("is_late", [False, True], ids=["in time", "at the deadline"])
@pytest.mark.parametrize(
    ("mode", "place"),
    [
        (mode, place)
        for mode in ("as it is", "compiled")
        for place in PLACES
        if (mode, place) != ("as it is", "compilers")
    ],
)
def test_a_solve_that_fails(monkeypatch, mode, place, is_late):
    """Ctrl-C and missing memory end more than the solve, always. An engine that is stopped may fail to clean up."""
    task, lacking = MODES[mode]
    run = Run()

    def solve_with(error):
        def fail(*_, **__):
            if is_late:
                run.deadline.start(0.0)
            raise error

        run.deadline.start(None)
        monkeypatch.setattr(*PLACES[place], fail)
        return solve(search, task, CLASSICAL - lacking, run)

    for stop in (KeyboardInterrupt, MemoryError):
        with pytest.raises(stop):
            solve_with(stop)
    outcome = Outcome.INTERRUPTED if is_late else Outcome.INTERNAL_ERROR
    for error, reason in ((TimeoutError("no luck"), "TimeoutError: no luck"), (SystemExit(1), "SystemExit: 1")):
        failure = solve_with(error)
        assert (failure.outcome, failure.reason) == (outcome, f"fake raised {reason}")


def test_an_engine_that_raises_just_before_the_deadline():
    planner = WrappedPlanner(engine_class(CLASSICAL, Mock(side_effect=OSError))(), get_environment())
    assert planner.solve(ONE_STEP, Mock(remaining=Mock(return_value=0.1))).outcome == Outcome.INTERNAL_ERROR


def test_a_solve_that_had_no_memory_for_an_atom_can_be_repeated(monkeypatch):
    def fail(*_):
        raise MemoryError

    engine = engine_class(
        CLASSICAL, lambda problem, _: result(Status.SOLVED_SATISFICING, SequentialPlan(steps(problem)))
    )
    planner = WrappedPlanner(engine(), get_environment())
    with monkeypatch.context() as patch, pytest.raises(MemoryError):
        patch.setattr(Fluent, "__call__", fail)
        planner.solve(ONE_STEP, Run().deadline)
    assert planner.solve(ONE_STEP, Run().deadline).plan == [1]


@pytest.mark.parametrize("seconds", [None, 0.0], ids=["in time", "at the deadline"])
def test_ctrl_c_stops_an_engine_that_cannot_clean_up(seconds):
    run = Run()

    def answer(*_):
        run.deadline.start(seconds)
        try:
            try:
                raise KeyboardInterrupt
            finally:
                raise OSError("the directory is not empty")
        finally:
            raise ValueError

    with pytest.raises(KeyboardInterrupt):
        solve(answer, run=run)


@pytest.mark.parametrize("hides_context", [False, True])
def test_an_engine_that_raises_after_an_earlier_ctrl_c(hides_context):
    def answer(*_):
        try:
            raise ValueError("no luck")
        except ValueError as error:
            if hides_context:
                error.__context__ = None
            raise

    try:
        raise KeyboardInterrupt
    except KeyboardInterrupt:
        failure = solve(answer)
    assert (failure.outcome, failure.reason) == (Outcome.INTERNAL_ERROR, "fake raised ValueError: no luck")


def test_the_engine_gets_the_time_that_is_left():
    timeouts = []

    def answer(_, timeout):
        timeouts.append(timeout)
        return result(Status.UNSOLVABLE_PROVEN)

    run = Run()
    for seconds in (None, 100.0, 0.0):
        run.deadline.start(seconds)
        last = solve(answer, run=run)
    unlimited, limited = timeouts
    assert unlimited is None
    assert 90 < limited < 100
    assert (last.outcome, last.reason) == (Outcome.INTERRUPTED, "the time limit was reached")


@pytest.mark.parametrize("seconds", [0.25, 0.0])
@pytest.mark.parametrize(("task", "lacking"), MODES.values(), ids=MODES)
def test_hardly_any_time_is_not_unlimited_time(task, lacking, seconds):
    """There can be none left although the deadline had not passed a moment before."""
    answer = Mock(return_value=result(Status.TIMEOUT))
    planner = WrappedPlanner(engine_class(CLASSICAL - lacking, answer)(), get_environment())
    planner.solve(task, Mock(remaining=Mock(return_value=seconds)))
    [(_, timeout)] = [call.args for call in answer.call_args_list]
    assert timeout == seconds


def test_the_engine_gets_the_time_that_the_compilers_leave(monkeypatch):
    deadline = Mock(remaining=Mock(return_value=100.0))
    compiled = Mock(side_effect=lambda: deadline.remaining.configure_mock(return_value=0.25))
    monkeypatch.setattr(CompilersPipeline, "destroy", compiled)
    answer = Mock(return_value=result(Status.TIMEOUT))
    WrappedPlanner(engine_class(CLASSICAL - {"NEGATIVE_CONDITIONS"}, answer)(), get_environment()).solve(
        NEGATIVE, deadline
    )
    compiled.assert_called_once()
    [(_, timeout)] = [call.args for call in answer.call_args_list]
    assert timeout == 0.25


def test_a_goal_that_holds_needs_no_engine():
    answer = solve(None, ClassicalTask(2, [0, 1], [0], []))
    assert (answer.outcome, answer.plan) == (Outcome.PLAN, [])


@pytest.mark.parametrize("status", [Status.UNSOLVABLE_PROVEN, Status.SOLVED_SATISFICING])
def test_what_the_engine_logs_goes_to_the_logger(caplog, status):
    def answer(problem, _):
        plan = SequentialPlan(steps(problem)) if status == Status.SOLVED_SATISFICING else None
        return result(status, plan, ["searching", "done"])

    with caplog.at_level(logging.DEBUG, "up_cpor"):
        solve(answer)
    assert [(record.levelname, record.message) for record in caplog.records] == [
        ("DEBUG", "fake: [INFO] searching"),
        ("DEBUG", "fake: [INFO] done"),
    ]


def test_features_that_are_not_compiled_away(monkeypatch):
    """First the environment has no compilers, which only matters to tasks that need them; then removing the negative
    conditions leaves a disjunctive one."""
    without = Environment()
    without.factory.preference_list = []
    task = ClassicalTask(3, [0], [2], [operator([], ([0, 1], [2], []), ([], [0], []))])
    monkeypatch.setattr(wrapped_planner, "_COMPILATIONS", wrapped_planner._COMPILATIONS[:1])
    assert solve(search, features={"ACTION_BASED", "FLAT_TYPING"}, environment=without).plan == [1]
    first = solve(None, task, {"ACTION_BASED", "FLAT_TYPING"}, environment=without)
    second = solve(None, task, {"ACTION_BASED", "FLAT_TYPING"})
    assert first.outcome == second.outcome == Outcome.UNSUPPORTED
    assert first.reason == "fake does not support DISJUNCTIVE_CONDITIONS, NEGATIVE_CONDITIONS"
    assert second.reason == "fake does not support DISJUNCTIVE_CONDITIONS"


def test_the_compilers_are_destroyed(monkeypatch):
    destroy = Mock()
    monkeypatch.setattr(CompilersPipeline, "destroy", destroy)
    task = ClassicalTask(3, [0], [2], [operator([], ([0, 1], [2], []), ([], [0], []))])
    solve(lambda *_: result(Status.UNSOLVABLE_PROVEN), task, {"ACTION_BASED", "FLAT_TYPING"})
    destroy.assert_called_once()


def test_nothing_is_started_after_the_deadline(monkeypatch):
    """The first time it passes while the compilers run, which are not interrupted. The second time it has passed."""
    run = Run()
    compiled = Mock(side_effect=lambda: run.deadline.start(0.0))
    monkeypatch.setattr(CompilersPipeline, "destroy", compiled)
    for _ in range(2):
        answer = solve(None, NEGATIVE, CLASSICAL - {"NEGATIVE_CONDITIONS"}, run)
        assert (answer.outcome, answer.reason) == (Outcome.INTERRUPTED, "the time limit was reached")
        compiled.assert_called_once()


def test_conditional_effects_become_actions():
    """There is one for each set of conditions that may be all those that hold, however many effects they have. None
    both adds and deletes a fact, not even one that can never be applied."""
    facts = range(3, 30)
    effects = [*[([0, 1], [fact], []) for fact in facts], *[([2], [], [fact]) for fact in facts]]
    effects.append(([0, 1, 2], [3], []))  # its condition holds if and only if the other two do
    values: list[list[bool]] = []

    def answer(problem, _):
        values.extend([effect.value.is_true() for effect in action.effects] for action in problem.actions)
        return result(Status.UNSOLVABLE_PROVEN)

    solve(answer, ClassicalTask(30, [], [3], [operator([], *effects)]), CLASSICAL - {"CONDITIONAL_EFFECTS"})
    assert values == [[False] * 27, [True] * 27, [True] * 27]


def test_too_many_sets_of_conditions():
    run = Run()
    run.deadline.start(0.1)
    task = ClassicalTask(41, [0], [40], [operator([], *[([fact], [40], []) for fact in range(40)])])
    assert solve(None, task, CLASSICAL - {"CONDITIONAL_EFFECTS"}, run).outcome == Outcome.INTERRUPTED


def holds(expression, state):
    if expression.is_fluent_exp():
        return expression in state
    if expression.is_not():
        return not holds(expression.arg(0), state)
    if expression.is_and() or expression.is_or():
        return (all if expression.is_and() else any)(holds(argument, state) for argument in expression.args)
    return expression.is_true()


def successor(action, state):
    """The atoms that are true after the action. Its effects must not contradict each other."""
    changes: dict[FNode, FNode] = {}
    for effect in action.effects:
        if holds(effect.condition, state):
            assert changes.setdefault(effect.fluent, effect.value) == effect.value
    return state.difference(changes) | {atom for atom, value in changes.items() if value.is_true()}


def random_operators(random, count):
    """Over four facts. Many of them delete a fact under one condition and add it under one or two others."""

    def some(most):
        return random.sample(range(4), random.randint(0, most))

    return [
        operator(some(3), *[(some(3), some(2), some(2)) for _ in range(random.randint(1, 4))]) for _ in range(count)
    ]


@pytest.mark.parametrize("lacking", [set(), {"CONDITIONAL_EFFECTS"}], ids=["one action", "an action for each case"])
def test_an_action_has_the_effects_of_its_operator(lacking):
    """In every state in which an operator is applicable, one of its actions is, unless it would change nothing."""
    from oracles import testing  # skips the test on a wheel

    by_any_of_three = operator([], ([], [], [0]), *[([fact], [0], []) for fact in (1, 2, 3)])
    operators = [by_any_of_three, *random_operators(Random(0), 200)]
    problems = []

    def answer(problem, _):
        problems.append(problem)
        return result(Status.UNSOLVABLE_PROVEN)

    solve(answer, ClassicalTask(4, [], [0], operators), CLASSICAL - lacking)
    [problem] = problems
    atoms = list(problem.initial_values)
    for number, op in enumerate(operators):
        actions = [action for action in problem.actions if action.name.split("_")[0] == f"o{number}"]
        for values in product([False, True], repeat=4):
            state = frozenset(compress(atoms, values))
            after = testing.progress(op, State(values))
            successors = [
                successor(action, state)
                for action in actions
                if all(holds(condition, state) for condition in action.preconditions)
            ]
            if not all(values[fact] for fact in op.precondition):
                assert not successors
            elif successors:
                assert successors == [set(compress(atoms, [after[fact] for fact in range(4)]))]
            else:
                assert after == State(values)


def search(problem, _):
    """The answer of an engine that finds a shortest plan or proves that there is none."""
    initial = frozenset(atom for atom, value in problem.initial_values.items() if value.is_true())
    plans: dict[frozenset, list[ActionInstance]] = {initial: []}
    states = [initial]
    for state in states:  # `states` grows while it is visited
        if all(holds(goal, state) for goal in problem.goals):
            return result(Status.SOLVED_OPTIMALLY, SequentialPlan(plans[state], problem.environment))
        for step in steps(problem):
            if all(holds(condition, state) for condition in step.action.preconditions):
                after = successor(step.action, state)
                if after not in plans:
                    plans[after] = [*plans[state], step]
                    states.append(after)
    return result(Status.UNSOLVABLE_PROVEN)


def test_tasks_of_different_sizes():
    planner = WrappedPlanner(engine_class(CLASSICAL, search)(), get_environment())
    for facts in (2, 4, 3):
        operators = [operator([fact], ([], [fact + 1], [fact])) for fact in range(facts - 1)]
        answer = planner.solve(ClassicalTask(facts, [0], [facts - 1], operators), Run().deadline)
        assert answer.plan == [*range(facts - 1)]


@pytest.mark.parametrize(
    "lacking",
    [
        {"CONDITIONAL_EFFECTS", "NEGATIVE_CONDITIONS", "DISJUNCTIVE_CONDITIONS"},
        {"CONDITIONAL_EFFECTS"},
        {"NEGATIVE_CONDITIONS"},
        {"DISJUNCTIVE_CONDITIONS"},
        set(),
    ],
    ids=lambda lacking: "lacks " + (", ".join(sorted(lacking)) or "nothing"),
)
def test_features_are_compiled_away(lacking):
    """The checked planner carries out the plans on the task and searches for one where the engine has found none."""
    from oracles import testing  # skips the test on a wheel

    features = set()

    def answer(problem, timeout):
        features.update(problem.kind.features)
        return search(problem, timeout)

    planner = WrappedPlanner(engine_class(CLASSICAL - lacking, answer)(), get_environment())
    checked = testing.CheckedPlanner(planner, testing.BfsPlanner(1000))
    random = Random(0)
    outcomes = set()
    for _ in range(50):
        initial, goal = random.sample(range(4), random.randint(1, 3)), random.sample(range(4), 3)
        task = ClassicalTask(4, initial, goal, random_operators(random, 3))
        outcomes.add(checked.solve(task, Run().deadline).outcome)
    assert outcomes == {Outcome.PLAN, Outcome.EXHAUSTED}
    conditions = {"CONDITIONAL_EFFECTS", "NEGATIVE_CONDITIONS", "DISJUNCTIVE_CONDITIONS"}
    assert features == {"ACTION_BASED", "FLAT_TYPING", *(conditions - lacking)}
