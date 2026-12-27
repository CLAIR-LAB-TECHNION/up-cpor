# SPDX-License-Identifier: GPL-3.0-or-later
"""The engines: parameters, statuses, results and the exchange with the user. That the planners are right is tested in
C++ and end to end."""

import gc
import io
import json
import logging
import math
import os
import pickle
import re
import signal
import sys
import threading
import time
import weakref
from collections.abc import Callable, Iterator, Mapping
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, suppress
from itertools import chain, combinations, count, product, takewhile, zip_longest
from types import FrameType
from typing import Any
from unittest.mock import Mock

import pytest
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.engines.results import LogLevel
from unified_planning.environment import Environment
from unified_planning.exceptions import UPNoSuitableEngineAvailableException, UPUsageError
from unified_planning.model.contingent import ContingentProblem, SensingAction
from unified_planning.shortcuts import (
    FALSE,
    TRUE,
    And,
    Equals,
    Exists,
    Fluent,
    Forall,
    InstantaneousAction,
    IntType,
    Not,
    Object,
    Or,
    Problem,
    UserType,
    Variable,
)

import up_cpor
from harness.validator import validate
from up_cpor import _core, dump, engine
from up_cpor._core import ClassicalResult
from up_cpor.engine import DEFAULT_COMPONENTS, ActionSelectionError, Components
from up_cpor.simulator import SDRSimulator

# The tests know which of the optional parts of a result are there.
CPORImpl: Any = engine.CPORImpl
SDRImpl: Any = engine.SDRImpl
Outcome: Any = ClassicalResult.Outcome

PLACE = UserType("place")
ROOM = UserType("room", PLACE)
A, B = Object("a", ROOM), Object("b", ROOM)
OPEN, LIT, DONE, ALLOWED = Fluent("open", x=ROOM), Fluent("lit", x=ROOM), Fluent("done"), Fluent("allowed")
SEEN = Fluent("seen", x=PLACE)
X = Variable("x", ROOM)


def rooms(
    parameters: Mapping[str, Any] | None = None,
    conditions: Callable[..., list[Any]] = lambda: [OPEN(A)],
    effects: Callable[..., list[Any]] = lambda: [(DONE, True)],
    goals: tuple[Any, ...] = (DONE,),
) -> ContingentProblem:
    """The doors of two rooms are open or not. `look` tells it, `unlock` opens a door that is not.

    The goal needs the action `finish`, which the arguments describe; functions get its parameters.
    """
    problem = ContingentProblem("rooms")
    problem.add_objects([A, B])
    problem.add_fluent(OPEN)
    for fluent in (LIT, DONE, SEEN, ALLOWED):
        problem.add_fluent(fluent, default_initial_value=fluent is ALLOWED)
    for room in (A, B):
        problem.add_unknown_initial_constraint(OPEN(room))
    look = SensingAction("look", x=ROOM)
    look.add_observed_fluent(OPEN(look.x))
    unlock = InstantaneousAction("unlock", x=ROOM)
    unlock.add_precondition(Not(OPEN(unlock.x)))
    unlock.add_effect(OPEN(unlock.x), True)
    finish = InstantaneousAction("finish", **parameters or {})
    for condition in conditions(*finish.parameters):
        finish.add_precondition(condition)
    for effect in effects(*finish.parameters):
        finish.add_effect(*effect)
    problem.add_actions([look, unlock, finish])
    for goal in goals:
        problem.add_goal(goal)
    return problem


def without(problem: ContingentProblem, *actions: str) -> ContingentProblem:
    remaining = [action for action in problem.actions if action.name not in actions]
    problem.clear_actions()
    problem.add_actions(remaining)
    return problem


def endless() -> Problem:
    """The goal wants two facts that exclude each other, and there are 40 switches to try in all combinations."""
    problem = Problem("endless")
    switches = [Fluent(f"switch{i}") for i in range(40)]
    left, right = Fluent("left"), Fluent("right")
    for fluent in (*switches, left, right):
        problem.add_fluent(fluent, default_initial_value=False)
    for on, off, name in ((left, right, "go_left"), (right, left, "go_right")):
        action = InstantaneousAction(name)
        action.add_effect(on, True)
        action.add_effect(off, False)
        problem.add_action(action)
    for switch in switches:
        for value in (True, False):
            action = InstantaneousAction(f"turn_{switch.name}_{value}")
            action.add_precondition(Not(switch) if value else switch)
            action.add_effect(switch, value)
            problem.add_action(action)
    problem.add_goal(And(left, right))
    return problem


def pigeons(holes: int) -> ContingentProblem:
    """One more pigeon than holes, and every pigeon is in a hole of its own. There is no such initial state, but it
    takes a SAT solver long to see that."""
    problem = ContingentProblem("pigeons")
    places = [[Fluent(f"pigeon{i}_in_{hole}")() for hole in range(holes)] for i in range(holes + 1)]
    for place in (*chain(*places), DONE()):
        problem.add_fluent(place.fluent(), default_initial_value=False)
    for of_one in places:
        problem.add_or_initial_constraint(of_one)
    for one, other in combinations(places, 2):
        for in_the_first, in_the_same in zip(one, other, strict=True):
            problem.add_or_initial_constraint([Not(in_the_first), Not(in_the_same)])
    problem.add_goal(DONE)
    return problem


def many_instances() -> Problem:
    """An action has eight million instances."""
    problem = Problem("instances")
    problem.add_objects([Object(f"room{i}", ROOM) for i in range(200)])
    problem.add_fluent(LIT, default_initial_value=False)
    action = InstantaneousAction("light", x=ROOM, y=ROOM, z=ROOM)
    action.add_effect(LIT(action.x), True)
    problem.add_action(action)
    return problem


LONG = {"grounding": many_instances(), "SAT solver": pigeons(12), "classical planner": endless()}
"""Problems that take minutes at least, by the component that needs them."""


def counter(bits: int) -> ContingentProblem:
    """Counts from 0 to 2**bits - 1, one step after the other. In between, a door has to be opened that may be open."""
    problem = ContingentProblem("counter")
    problem.add_object(A)
    problem.add_fluent(OPEN)
    problem.add_unknown_initial_constraint(OPEN(A))
    unlock = InstantaneousAction("unlock")
    unlock.add_effect(OPEN(A), True)
    problem.add_action(unlock)
    lower: list[Any] = []
    for number in range(bits):
        bit = Fluent(f"bit{number}")
        problem.add_fluent(bit, default_initial_value=False)
        step = InstantaneousAction(f"step{number}")
        for condition in (*lower, Not(bit)):
            step.add_precondition(condition)
        for one in lower:
            step.add_effect(one, False)
        step.add_effect(bit, True)
        problem.add_action(step)
        lower.append(bit)
    for condition in (OPEN(A), *lower):
        problem.add_goal(condition)
    return problem


class Scripted(_core.ClassicalPlanner):
    """Does what it is told in one call after another; plans with FF for None and after the last one."""

    def __init__(self, *script: ClassicalResult | BaseException | None):
        super().__init__()
        self.script = list(script)
        self.calls = 0

    def solve(self, task, deadline):
        self.calls += 1
        answer = self.script.pop(0) if self.script else None
        if isinstance(answer, BaseException):
            raise answer
        return answer or DEFAULT_COMPONENTS.classical_planner.solve(task, deadline)


def scripted(*script: ClassicalResult | BaseException | None) -> Components:
    return DEFAULT_COMPONENTS._replace(classical_planner=Scripted(*script))


def answer(outcome: Any, reason: str = "") -> ClassicalResult:
    return ClassicalResult(outcome, reason=reason)


def steps(planner: Any, reports: Mapping[Any, Any]) -> Iterator[str]:
    """What the planner does until it knows the goal; `reports` has the values of the observed fluents."""
    while (action := planner.get_action()) is not None:
        yield str(action)
        observed = OPEN(action.actual_parameters[0]) if action.action.name == "look" else None
        planner.update({} if observed is None else {observed: reports[observed]})


def executed(planner: Any, reports: Mapping[Any, Any]) -> list[str]:
    return list(steps(planner, reports))


# The kind


FEATURES: dict[str, ContingentProblem] = {
    "ACTION_BASED": rooms(),
    "CONTINGENT": rooms(),
    "UNDEFINED_INITIAL_SYMBOLIC": rooms(),
    "FLAT_TYPING": rooms(),
    "HIERARCHICAL_TYPING": rooms({"x": PLACE}, lambda x: [], lambda x: [(SEEN(x), True)], (SEEN(A), SEEN(B))),
    "NEGATIVE_CONDITIONS": rooms(goals=(DONE, Not(LIT(A)))),
    "DISJUNCTIVE_CONDITIONS": rooms(conditions=lambda: [Or(OPEN(A), OPEN(B))]),
    "EQUALITIES": rooms(
        {"x": ROOM, "y": ROOM}, lambda x, y: [Not(Equals(x, y)), OPEN(x), OPEN(y)], lambda x, y: [(DONE, True)]
    ),
    "EXISTENTIAL_CONDITIONS": rooms(conditions=lambda: [Exists(OPEN(X), X)]),
    "UNIVERSAL_CONDITIONS": rooms(conditions=lambda: [Forall(OPEN(X), X)]),
    "CONDITIONAL_EFFECTS": rooms(conditions=list, effects=lambda: [(DONE, True, OPEN(A))]),
    "FORALL_EFFECTS": rooms(effects=lambda: [(LIT(X), True, TRUE(), [X])], goals=(LIT(A), LIT(B))),
    "FLUENTS_IN_BOOLEAN_ASSIGNMENTS": rooms(conditions=list, effects=lambda: [(DONE, OPEN(A))]),
    "STATIC_FLUENTS_IN_BOOLEAN_ASSIGNMENTS": rooms(effects=lambda: [(DONE, ALLOWED)]),
}


@pytest.mark.parametrize("feature", FEATURES)
def test_every_feature_works(feature):
    problem = FEATURES[feature]
    assert feature in problem.kind.features
    assert CPORImpl.supports(problem.kind)
    assert SDRImpl.supports(problem.kind)
    result = CPORImpl().solve(problem)
    assert result.status == Status.SOLVED_SATISFICING
    assert validate(problem, result.plan).result == "valid"


def test_all_features_may_come_together():
    problem = rooms(
        {"x": ROOM, "y": PLACE},
        lambda x, y: [Not(Equals(x, y)), Or(OPEN(x), LIT(x)), Exists(OPEN(X), X), Forall(Or(OPEN(X), Not(SEEN(X))), X)],
        lambda x, y: [(LIT(X), True, OPEN(X), [X]), (SEEN(y), OPEN(x)), (DONE, ALLOWED)],
        (DONE, LIT(A), LIT(B), SEEN(B)),
    )
    for planner in (CPORImpl, SDRImpl):
        assert planner.supported_kind().features == problem.kind.features == FEATURES.keys()
        assert planner.supports(problem.kind)
        assert planner.supported_kind() is not planner.supported_kind()  # the caller may change it
    assert validate(problem, CPORImpl().solve(problem).plan).result == "valid"
    for a, b in product((True, False), repeat=2):
        environment = SDRSimulator(problem, world={OPEN(A): a, OPEN(B): b})
        planner = SDRImpl(problem)
        while (action := planner.get_action()) is not None:
            planner.update(environment.apply(action))
        assert environment.is_goal_reached()


def test_an_action_that_needs_what_never_holds_is_left_out():
    """No room is seen initially, and no action changes that."""
    problem = rooms()
    leave = InstantaneousAction("leave", x=ROOM)
    leave.add_precondition(SEEN(leave.x))
    leave.add_effect(DONE, True)
    problem.add_action(leave)
    result, expected = CPORImpl().solve(problem), CPORImpl().solve(rooms())
    assert validate(problem, result.plan).result == "valid"
    assert result.metrics["actions"] == expected.metrics["actions"]


def test_conditional_effects_on_a_hidden_fluent():
    """Without a sensing action there is no plan. With one, the plan branches."""
    problem = rooms(conditions=list, effects=lambda: [(LIT(A), True, OPEN(A)), (LIT(B), True, Not(OPEN(A)))])
    for number, room in enumerate((A, B)):
        end = InstantaneousAction(f"end{number}")
        end.add_precondition(LIT(room))
        end.add_effect(DONE, True)
        problem.add_action(end)
    blind = without(problem.clone(), "look", "unlock")
    assert CPORImpl().solve(blind).status == Status.UNSOLVABLE_INCOMPLETELY
    result = CPORImpl().solve(without(problem, "unlock"))
    assert validate(problem, result.plan).result == "valid"
    assert "end0" in str(result.plan)
    assert "end1" in str(result.plan)


# Statuses


def changed(change: Callable[[ContingentProblem], object]) -> ContingentProblem:
    problem = rooms()
    change(problem)
    return problem


def contradict(problem: ContingentProblem) -> None:
    problem.add_or_initial_constraint([OPEN(A)])
    problem.add_or_initial_constraint([Not(OPEN(A))])


UNSOLVABLE, UNSUPPORTED = Status.UNSOLVABLE_INCOMPLETELY, Status.UNSUPPORTED_PROBLEM

FAILURES: dict[str, tuple[ContingentProblem, list[ClassicalResult | Exception], Status, str, str]] = {
    "no plan": (without(rooms(), "finish"), [], UNSOLVABLE, "planning", "exhausted: the problem has no solution, .*"),
    "search given up": (rooms(), [answer(Outcome.CUT_OFF, "too large")], UNSOLVABLE, "planning", "too large"),
    "task not understood": (rooms(), [answer(Outcome.UNSUPPORTED, "odd")], UNSOLVABLE, "planning", "odd: this .*"),
    "planner broken": (rooms(), [answer(Outcome.INTERNAL_ERROR, "oh")], Status.INTERNAL_ERROR, "planning", "oh"),
    "exception": (rooms(), [KeyError("lost")], Status.INTERNAL_ERROR, "planning", "KeyError: 'lost'"),
    "runtime error": (rooms(), [RuntimeError("lost")], Status.INTERNAL_ERROR, "planning", "RuntimeError: lost"),
    "value error": (rooms(), [ValueError("lost")], Status.INTERNAL_ERROR, "planning", "ValueError: lost"),
    "no memory for the helper": (rooms(), [answer(Outcome.OUT_OF_MEMORY)], Status.MEMOUT, "planning", "memory .*"),
    "no memory here": (rooms(), [MemoryError()], Status.MEMOUT, "planning", "memory .*"),
    "time limit": (rooms(), [answer(Outcome.INTERRUPTED)], Status.TIMEOUT, "planning", "the time limit .*"),
    "kind": (
        changed(lambda p: p.add_fluent(Fluent("level", IntType(0, 9)), default_initial_value=0)),
        [],
        UNSUPPORTED,
        "grounding",
        "unsupported features: .*INT_FLUENTS.*",
    ),
    "missing value": (
        changed(lambda p: p.add_fluent(Fluent("missing"))),
        [],
        UNSUPPORTED,
        "grounding",
        "missing has no constant initial value",
    ),
    "no initial state": (changed(contradict), [], UNSUPPORTED, "planning", "contradict .*"),
}
"""The last column is a pattern for the end of the reason."""


@pytest.mark.filterwarnings("ignore:We cannot establish")
@pytest.mark.parametrize(("problem", "script", "status", "stage", "reason"), FAILURES.values(), ids=FAILURES)
def test_failures_have_a_status_a_stage_and_a_reason(caplog, problem, script, status, stage, reason):
    """The output stream gets them as well, and the log has the traceback of an internal error."""
    stream = io.StringIO()
    result = CPORImpl(_components=scripted(*script)).solve(problem, output_stream=stream)
    assert (result.status, result.plan, result.metrics["stage"]) == (status, None, stage)
    [message] = result.log_messages
    assert (message.level, result.engine_name) == (LogLevel.ERROR, "CPORPlanning")
    assert re.search(f"{reason}$", result.metrics["reason"])
    assert result.metrics["reason"] in message.message
    assert stage in message.message
    assert stream.getvalue() == f"{status.name}: {message.message}\n"
    errors = [record for record in caplog.records if record.levelno == logging.ERROR]
    assert [bool(error.exc_info) for error in errors] == [True] * (status == Status.INTERNAL_ERROR)


@pytest.mark.filterwarnings("ignore:We cannot establish")
@pytest.mark.parametrize(("problem", "script", "status", "stage", "reason"), FAILURES.values(), ids=FAILURES)
def test_failures_online_are_exceptions(problem, script, status, stage, reason):
    """They can also be sent to another process."""
    with pytest.raises(ActionSelectionError) as error:
        SDRImpl(problem, _components=scripted(*script)).get_action()
    assert (error.value.status, error.value.stage) == (status, stage)
    assert re.search(f"{reason}$", error.value.reason)
    assert str(error.value) == f"{status.name}: {stage} ended: {error.value.reason}"
    assert error.value.__cause__ is not None
    received = pickle.loads(pickle.dumps(error.value))
    assert (str(received), vars(received)) == (str(error.value), vars(error.value))


@pytest.mark.parametrize(
    ("function", "stage"),
    [("_Work", None), ("ground", "grounding"), ("contingent_plan", "export")],
    ids=["start", "grounding", "export"],
)
@pytest.mark.parametrize(
    ("error", "status"),
    [(MemoryError(), Status.MEMOUT), (_core.Interrupted(), Status.TIMEOUT), (OSError(), Status.INTERNAL_ERROR)],
    ids=["memory", "time", "other"],
)
def test_failures_outside_the_core(monkeypatch, tmp_path, function, stage, error, status):
    """If the plan cannot be exported, the trace has its graph."""
    monkeypatch.setattr(engine, function, Mock(side_effect=error))
    result = CPORImpl(trace_path=tmp_path / "trace").solve(rooms())
    assert (result.status, result.plan, (result.metrics or {}).get("stage")) == (status, None, stage)
    [message] = result.log_messages
    assert message.message
    assert (message.level, result.engine_name) == (LogLevel.ERROR, "CPORPlanning")
    if stage == "export":
        assert lines(tmp_path / "trace")[-1]["event"] == "plan_graph"


def test_an_unsupported_kind_raises_only_on_request():
    problem = FAILURES["kind"][0]
    with pytest.raises(UPUsageError):
        SDRImpl(problem, error_on_failed_checks=True)
    planner = CPORImpl()
    planner.error_on_failed_checks = True
    with pytest.raises(UPUsageError):
        planner.solve(problem)


# Limits and signals


@contextmanager
def lasting(least: float) -> Iterator[None]:
    """Checks that a block takes this time and ends soon after it. On a busy machine that can take a while, but not much
    time of the processor."""
    start, start_of_work = time.monotonic(), time.process_time()
    yield
    assert time.process_time() - start_of_work < least + 2
    assert least <= time.monotonic() - start < least + 15


@pytest.mark.parametrize("problem", LONG.values(), ids=LONG)
def test_the_time_limit_holds_in_every_component(problem):
    planner = CPORImpl()
    for limit in (0, 0.5):
        with lasting(limit):
            result = planner.solve(problem, timeout=limit)
        assert result.status == Status.TIMEOUT
        [seconds] = re.findall(r"ended after (.*) s:", result.log_messages[0].message)
        assert limit <= float(seconds) < limit + 15
    assert planner.solve(rooms()).status == Status.SOLVED_SATISFICING


def test_the_time_limit_holds_outside_the_core(monkeypatch, tmp_path):
    functions = [(engine, "ground"), (dump, "problem"), (dump, "plan_graph"), (engine, "contingent_plan")]
    calls = [Mock(side_effect=getattr(module, name)) for module, name in functions]
    for (module, name), call in zip(functions, calls, strict=True):
        monkeypatch.setattr(module, name, call)
    CPORImpl(trace_path=tmp_path / "trace").solve(rooms(), timeout=60)
    for call in calls:
        [*_, deadline] = call.call_args.args
        assert 0 < deadline.remaining() < 60


PLANNER = CPORImpl()


def plan_of(problem: Problem, timeout: float) -> Any:
    return PLANNER.solve(problem, timeout=timeout).plan


def first_action_for(problem: Problem, timeout: float) -> Any:
    return SDRImpl(problem, timeout=timeout).get_action()


@pytest.mark.parametrize("plan", [plan_of, first_action_for])
@pytest.mark.parametrize("problem", LONG.values(), ids=LONG)
def test_ctrl_c_stops_every_component(leaves_no_child, plan, problem):
    """It comes from another thread, which runs while this one plans. The next solve is not affected."""
    gc.collect()  # Python would ignore it in the __del__() of an older object
    timer = threading.Timer(0.5, lambda: os.kill(os.getpid(), signal.SIGINT))
    with lasting(0.5), pytest.raises(KeyboardInterrupt):
        timer.start()
        plan(problem, timeout=20)
    assert plan(rooms(), timeout=60) is not None


@pytest.mark.parametrize(("problem", "stage"), [("many_instances()", "grounding"), ("counter(16)", "export")])
def test_the_memory_limit_of_the_process(output_of, problem, stage):
    """The solve ends, and the engine can solve another problem."""
    script = f"""
from python.test_engine import *
problem, planner = {problem}, CPORImpl()
limit_memory(2**25)
for given in (problem, rooms()):
    result = planner.solve(given)
    print(result.status.name, result.metrics.get("stage"), result.log_messages[0].message)
"""
    first, second = output_of(script).splitlines()
    assert first.startswith(f"MEMOUT {stage}")
    assert "the memory is exhausted" in first
    assert second.startswith("SOLVED_SATISFICING")


def test_the_memory_of_a_solve_can_be_used_after_it(output_of):
    """Also for other purposes than that which it had."""
    script = """
import mmap
from python.test_engine import *
def fail(*_):
    limit_memory(2**24)
    blocks = []
    while True:
        blocks.append(bytes(2**16))
bytes(2**24)  # from now on, malloc() keeps that much
engine.ground = fail
print(CPORImpl().solve(rooms()).status.name)
mmap.mmap(-1, 2**23)
"""
    assert output_of(script) == "MEMOUT\n"


# Parameters

INVALID: dict[str, list[Any]] = {
    "random_seed": [-1, 2**64, 1.5, "0", None, True],
    "sample_size": [0, 2**31, "2", None],
    "sampler": ["best", None, ["random"]],
    "verbosity": [-1, 4, "1", True],
    "trace_path": [3],
}


@pytest.mark.parametrize("make", [CPORImpl, lambda **parameters: SDRImpl(rooms(), **parameters)], ids=["CPOR", "SDR"])
@pytest.mark.parametrize(("name", "value"), [(name, value) for name, values in INVALID.items() for value in values])
def test_invalid_parameters(make, name, value):
    with pytest.raises(UPUsageError, match=rf"^{name} must be .*, not {re.escape(repr(value))}$"):
        make(**{name: value})


@pytest.mark.parametrize(
    ("make", "own"), [(CPORImpl, "reuse"), (lambda **parameters: SDRImpl(rooms(), **parameters), "timeout")]
)
def test_unknown_parameters(make, own):
    with pytest.raises(UPUsageError) as error:
        make(samples=3, random_seed=1, bOnline=True)
    names = f"random_seed, sample_size, sampler, verbosity, trace_path, {own}"
    assert str(error.value) == f"unknown parameters: bOnline, samples; there are {names}"


@pytest.mark.parametrize("sampler", ["random", "diverse"])
def test_the_largest_parameters(sampler):
    largest = {"random_seed": 2**64 - 1, "sample_size": 2**31 - 1, "sampler": sampler}
    assert CPORImpl(**largest).solve(rooms(), timeout=math.inf).status == Status.SOLVED_SATISFICING
    assert SDRImpl(rooms(), timeout=math.inf, **largest).get_action() is not None


@pytest.mark.parametrize(
    "make",
    [
        lambda: CPORImpl(timeout=3),
        lambda: CPORImpl(reuse=1),
        lambda: SDRImpl(rooms(), reuse=False),
        lambda: CPORImpl().solve(rooms(), depth=3),
    ],
)
def test_invalid_parameters_of_one_engine(make):
    with pytest.raises(UPUsageError):
        make()


def change_time_limit(problem: ContingentProblem, timeout: Any) -> None:
    planner = SDRImpl(problem, timeout=60)
    try:
        planner.timeout = timeout
    finally:
        assert planner.timeout == 60


@pytest.mark.parametrize("call", [CPORImpl().solve, SDRImpl, change_time_limit], ids=["CPOR", "SDR", "SDR later"])
@pytest.mark.parametrize("timeout", [-1, "1", float("nan"), True, pytest.param(2**1024, id="too large")])
def test_invalid_time_limits(call, timeout):
    with pytest.raises(UPUsageError, match="timeout"):
        call(rooms(), timeout=timeout)


def lines(path) -> list[dict[str, Any]]:
    return [json.loads(line) for line in path.read_text().splitlines()]


def six_rooms() -> ContingentProblem:
    """Six doors are open or not, independently of each other, and all have to be open."""
    problem = rooms(conditions=lambda: [Forall(OPEN(X), X)])
    more = [Object(f"room{i}", ROOM) for i in range(4)]
    problem.add_objects(more)
    for room in more:
        problem.add_unknown_initial_constraint(OPEN(room))
    return problem


def test_the_seed_decides_the_plan():
    plans = [str(CPORImpl(random_seed=seed).solve(six_rooms()).plan) for seed in (0, 1, 2, 3, 4)]
    assert len(set(plans)) > 1
    assert plans[3] == str(CPORImpl(random_seed=3).solve(six_rooms()).plan)
    assert plans[0] == str(CPORImpl().solve(six_rooms()).plan)


def test_an_engine_can_be_used_again():
    """What it returns does not depend on the solves before."""

    def solved(planner: Any, problem: Problem) -> tuple[str, dict[str, str]]:
        result = planner.solve(problem)
        counters = {name: value for name, value in result.metrics.items() if not name.endswith("_seconds")}
        return str(result.plan), counters

    planner = CPORImpl(random_seed=3)
    for problem in (six_rooms(), rooms(), six_rooms()):
        assert solved(planner, problem) == solved(CPORImpl(random_seed=3), problem)


@pytest.mark.parametrize(("parameters", "size"), [({}, 2), ({"sample_size": 1}, 1), ({"sample_size": 5}, 5)])
def test_the_sample_size_is_the_number_of_worlds(tmp_path, parameters, size):
    CPORImpl(**parameters, verbosity=1, trace_path=tmp_path / "trace").solve(six_rooms())
    first = next(line for line in lines(tmp_path / "trace") if line["event"] == "plan")
    assert first["worlds"] == size


def test_the_sampler_chooses_the_worlds(tmp_path):
    """The second world of a diverse sample is as different from the first one as possible."""

    def opposite(literal: str) -> str:
        return literal.removeprefix("not ") if literal.startswith("not ") else f"not {literal}"

    for parameters, is_opposite in (({}, False), ({"sampler": "random"}, False), ({"sampler": "diverse"}, True)):
        CPORImpl(**parameters, verbosity=3, trace_path=tmp_path / "trace").solve(six_rooms())
        first, second, *_ = (line["literals"] for line in lines(tmp_path / "trace") if line["event"] == "world")
        assert (set(second) == set(map(opposite, first))) == is_opposite


def test_reuse_saves_work():
    plain, reusing = (CPORImpl(reuse=reuse).solve(six_rooms()) for reuse in (False, True))
    for result in (plain, reusing):
        assert validate(six_rooms(), result.plan).result == "valid"
    assert int(reusing.metrics["nodes"]) < int(plain.metrics["nodes"])
    assert int(reusing.metrics["reuse"]) > 0
    assert "reuse" not in plain.metrics


# Reports


def test_verbosity_and_the_output_stream(caplog):
    """Each level adds reports, and none of them changes the plan."""
    caplog.set_level(logging.DEBUG, "up_cpor")
    expected: set[str] = set()
    plans = set()
    for verbosity, names in enumerate(
        [set(), {"plan", "precondition_witness"}, {"branch", "reuse"}, {"consistent", "entails", "world", "witness"}]
    ):
        caplog.clear()
        stream = io.StringIO()
        plans.add(str(CPORImpl(verbosity=verbosity).solve(six_rooms(), output_stream=stream).plan))
        expected |= names
        assert {message.split()[0] for message in caplog.messages[:-1]} == expected
        assert {record.message.split()[0] for record in caplog.records if record.levelno == logging.INFO} == (
            expected & {"plan", "precondition_witness"} | {"SOLVED_SATISFICING:"}
        )
        assert caplog.messages[-1].startswith("SOLVED_SATISFICING: a plan with")
        assert stream.getvalue().splitlines() == caplog.messages
    assert len(plans) == 1


def test_the_trace_file(tmp_path):
    """It has the problem, the reports that the output stream gets, and the plan graph, also where planning failed. A
    new solve starts it anew."""
    components = scripted()
    planner = CPORImpl(trace_path=tmp_path / "trace", verbosity=2, _components=components)
    for script, is_open in (([], False), ([None, answer(Outcome.CUT_OFF)], True)):
        components.classical_planner.script = script
        stream = io.StringIO()
        result = planner.solve(six_rooms(), output_stream=stream)
        problem, *events, graph = lines(tmp_path / "trace")
        assert (problem["event"], graph["event"]) == ("problem", "plan_graph")
        [*reports, _] = stream.getvalue().splitlines()
        assert [event["event"] for event in events] == [report.split()[0] for report in reports]
        assert {event["event"] for event in events} >= {"plan", "branch"}
        nodes = graph["nodes"]
        assert ("open" in (nodes[0]["if_false"], nodes[0]["if_true"])) == is_open
        branches = [(event["node"], event["action"]) for event in events if event["event"] == "branch"]
        assert branches == [(node["node"], node["action"]) for node in nodes if "if_true" in node]
        for event in events:
            if event["event"] == "reuse":
                assert event["node"] in nodes[event["after"]].values()
        assert (result.metrics.get("reuse", "0")) == str(sum(event["event"] == "reuse" for event in events))
    planner.solve(changed(lambda problem: problem.add_fluent(Fluent("missing"))))
    assert lines(tmp_path / "trace") == []


@pytest.mark.parametrize(
    ("error", "events"),
    [
        (answer(Outcome.CUT_OFF), ["problem", "plan_graph"]),
        (answer(Outcome.INTERRUPTED), ["problem"]),
        (MemoryError(), ["problem"]),
        (KeyboardInterrupt(), ["problem"]),
    ],
    ids=["no plan", "time limit", "no memory", "Ctrl-C"],
)
def test_the_plan_graph_of_a_failure_is_written_if_there_is_time_and_memory_for_it(tmp_path, error, events):
    with suppress(KeyboardInterrupt):
        result = CPORImpl(trace_path=tmp_path / "trace", _components=scripted(None, error)).solve(six_rooms())
        assert result.status in (Status.UNSOLVABLE_INCOMPLETELY, Status.TIMEOUT, Status.MEMOUT)
        assert result.metrics["nodes"] == "1"
    assert [line["event"] for line in lines(tmp_path / "trace")] == events


@pytest.fixture(params=["missing/trace", "", "/dev/full"], ids=["missing folder", "no name", "full disk"])
def unwritable(request, tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    if request.param == "/dev/full" and not os.path.exists(request.param):
        pytest.skip("there is no device that is always full")
    return request.param


def test_a_trace_file_that_cannot_be_written(caplog, unwritable):
    """What is missing in a file that was opened is reported when it is closed."""
    result = CPORImpl(trace_path=unwritable).solve(rooms())
    assert (result.status, result.plan) == (Status.INTERNAL_ERROR, None)
    assert re.match("FileNotFoundError|OSError", result.metrics["reason"])
    with pytest.raises(ActionSelectionError) as error:
        SDRImpl(rooms(), trace_path=unwritable)
    assert error.value.status == Status.INTERNAL_ERROR
    reports = [message for message in caplog.messages if message.startswith("the trace file is not complete: ")]
    assert len(reports) == (2 if unwritable == "/dev/full" else 0)


@pytest.mark.parametrize("problem", [rooms(), without(rooms(), "finish")], ids=["plan", "no plan"])
def test_an_output_stream_that_cannot_be_written(problem):
    class Closed(io.StringIO):
        def write(self, text):
            raise BrokenPipeError

    expected = CPORImpl().solve(problem).status
    result = CPORImpl().solve(problem, output_stream=Closed())
    assert result.plan is None
    assert result.status == (Status.INTERNAL_ERROR if expected == Status.SOLVED_SATISFICING else expected)


def test_the_package_logs_nothing_unless_asked_to():
    assert any(isinstance(handler, logging.NullHandler) for handler in logging.getLogger("up_cpor").handlers)


def test_the_times_of_a_stage_add_up(monkeypatch):
    """Also if a part of it fails."""
    monkeypatch.setattr(engine, "time", Mock(perf_counter=Mock(side_effect=[1, 1003, 2000, 2003, 3000, 3001.5])))
    work = engine._Work(engine.Parameters())
    work.during("planning", list)
    with pytest.raises(ZeroDivisionError):
        work.during("planning", lambda: 1 / 0)
    work.during("export", list)
    assert work.metrics() == {"planning_seconds": "1005.000000", "export_seconds": "1.500000"}


def test_metrics():
    """They are those of one solve. Its message gives three of them."""
    planner = CPORImpl()
    planner.solve(six_rooms())
    start = time.perf_counter()
    result = planner.solve(six_rooms())
    duration = time.perf_counter() - start
    metrics = result.metrics
    [message] = result.log_messages
    assert message.level == LogLevel.INFO
    assert re.findall(r"\d+", message.message) == [
        metrics[name] for name in ("nodes", "classical_planner_calls", "reuse")
    ]
    assert (metrics["facts"], metrics["actions"]) == ("7", "13")  # one and two for each room, and one for the goal
    assert all(isinstance(value, str) for value in metrics.values())
    assert {name for name in metrics if not name.endswith("_seconds")} >= {
        *("facts", "actions", "nodes", "reuse"),
        *("classical_planner_calls", "translation_calls", "belief_calls", "sat_calls"),
    }
    seconds = {name.removesuffix("_seconds"): float(value) for name, value in metrics.items() if "_seconds" in name}
    assert seconds.keys() >= {"grounding", "planning", "export", "belief", "sat", "sampling", "translation"}
    assert seconds["planning"] > seconds["classical_planner"] > 0
    assert sum(seconds[stage] for stage in ("grounding", "planning", "export")) < duration + 1e-5  # they are rounded


def test_a_goal_that_holds_initially_needs_no_plan(tmp_path):
    result = CPORImpl(trace_path=tmp_path / "trace").solve(rooms(goals=(ALLOWED,)))
    assert result.plan.root_node is None
    assert re.findall(r"\d+", result.log_messages[0].message) == ["0", "0", "0"]
    assert lines(tmp_path / "trace")[-1] == {"event": "plan_graph", "root": "goal", "nodes": []}


def test_ignored_arguments_give_a_warning():
    """The warnings name the line that calls solve()."""
    ignored = {"heuristic": lambda state: 0.0, "warm_start_plan": CPORImpl().solve(rooms()).plan}
    for names in (["heuristic"], ["warm_start_plan"], ["heuristic", "warm_start_plan"]):
        with pytest.warns(UserWarning) as warnings:
            result = CPORImpl().solve(rooms(), **{name: ignored[name] for name in names})
        assert result.status == Status.SOLVED_SATISFICING
        assert [str(warning.message) for warning in warnings] == [f"CPORPlanning ignores {name}" for name in names]
        assert {warning.filename for warning in warnings} == {__file__}


# The factory of unified-planning


@pytest.fixture
def factory():
    environment = Environment()
    environment.credits_stream = None
    environment.factory.add_engine("CPORPlanning", "up_cpor.engine", "CPORImpl")
    environment.factory.add_engine("SDRPlanning", "up_cpor.engine", "SDRImpl")
    return environment.factory


def test_the_engines_are_called_by_name_or_chosen_by_kind(factory):
    problem = rooms()
    by_kind = {"problem_kind": problem.kind, "optimality_guarantee": "SATISFICING"}
    for choice in ({"name": "CPORPlanning", "params": {"random_seed": 1}}, by_kind):
        with factory.OneshotPlanner(**choice) as planner:
            assert planner.name == "CPORPlanning"
            assert planner.solve(problem).status == Status.SOLVED_SATISFICING
    for choice in ({"name": "SDRPlanning", "params": {"random_seed": 1}}, {}):
        with factory.ActionSelector(problem, **choice) as planner:
            assert planner.name == "SDRPlanning"
            assert executed(planner, {OPEN(A): TRUE(), OPEN(B): TRUE()})[-1] == "finish"
    with pytest.raises(UPNoSuitableEngineAvailableException):
        factory.OneshotPlanner(**by_kind | {"optimality_guarantee": "SOLVED_OPTIMALLY"})


def test_the_method_that_older_versions_call():
    planner = CPORImpl()
    assert planner._solve(rooms()).status == Status.SOLVED_SATISFICING
    stream = io.StringIO()
    with pytest.warns(UserWarning, match="ignores heuristic"):
        assert planner._solve(rooms(), lambda state: 0.0, 0, stream).status == Status.TIMEOUT
    assert stream.getvalue().startswith("TIMEOUT: ")


def test_the_credits(factory):
    stream = io.StringIO()
    factory.environment.credits_stream = stream
    factory.OneshotPlanner(name="CPORPlanning")
    factory.ActionSelector(rooms(), name="SDRPlanning")
    for name in ("Brafman", "Shani", "Maliah", "Komarnitski", "Horen", "Socher", "Bebin", "Adi", "Azran"):
        assert stream.getvalue().count(name) >= 2
    assert up_cpor.CREDITS.license == "GPL-3.0-or-later"


@pytest.mark.filterwarnings("ignore:This process .* is multi-threaded")
def test_a_solve_in_parallel_processes(factory):
    problem = six_rooms()
    with factory.OneshotPlanner(names=["CPORPlanning"] * 2, params=[{"random_seed": s} for s in (0, 1)]) as planner:
        result = planner.solve(problem)
    assert validate(problem, result.plan).result == "valid"
    for observation, _ in result.plan.root_node.children:
        assert observation.keys() <= {OPEN(room) for room in problem.all_objects}


# Online


def test_an_execution():
    problem, components = rooms(conditions=lambda: [OPEN(A), OPEN(B)]), scripted()
    with SDRImpl(problem, _components=components) as planner:
        assert "classical_planner_calls" not in planner.metrics
        assert set(executed(planner, {OPEN(A): FALSE(), OPEN(B): TRUE()})[:-1]) == {"look(a)", "look(b)", "unlock(a)"}
        assert planner.get_action() is None
        assert int(planner.metrics["classical_planner_calls"]) == components.classical_planner.calls > 1
        assert (planner.metrics["facts"], planner.metrics["actions"]) == ("3", "5")


def test_the_planners_use_the_given_belief():
    belief = Mock(side_effect=DEFAULT_COMPONENTS.initial_belief)
    components = DEFAULT_COMPONENTS._replace(initial_belief=belief)
    assert CPORImpl(_components=components).solve(rooms()).status == Status.SOLVED_SATISFICING
    assert belief.call_count == 1
    assert SDRImpl(rooms(), _components=components).get_action() is not None
    assert belief.call_count == 2


def test_an_action_is_given_until_its_report():
    problem = rooms()
    planner = SDRImpl(problem)
    action = planner.get_action()
    assert action.action is problem.action("look")
    assert planner.get_action() is action


def test_reports_that_do_not_fit_change_nothing():
    planner = SDRImpl(rooms())
    with pytest.raises(UPUsageError):
        planner.update({})  # no action was given yet
    look = planner.get_action()
    fluent = OPEN(look.actual_parameters[0])
    other = OPEN(B if fluent == OPEN(A) else A)
    for report in (
        {},
        None,
        {other: TRUE()},
        {fluent: TRUE(), other: TRUE()},
        {fluent: True},
        {fluent: fluent},
        {Not(fluent): FALSE()},
        {str(fluent): TRUE()},
    ):
        with pytest.raises(UPUsageError):
            planner.update(report)
    assert planner.get_action() is look
    planner.update({fluent: TRUE()})
    with pytest.raises(UPUsageError):
        planner.update({fluent: FALSE()})  # a second report on the same action
    finish = planner.get_action()
    assert finish.action.name == "finish"
    for report in (None, {fluent: TRUE()}):
        with pytest.raises(UPUsageError):
            planner.update(report)
    planner.update({})
    assert planner.get_action() is None
    with pytest.raises(UPUsageError):
        planner.update({})  # the goal is reached


def test_a_call_that_failed_can_be_repeated(tmp_path):
    failures: list[tuple[Any, Status]] = [
        (answer(Outcome.INTERRUPTED), Status.TIMEOUT),
        (MemoryError(), Status.MEMOUT),
        (KeyError(), Status.INTERNAL_ERROR),
        (answer(Outcome.CUT_OFF), Status.UNSOLVABLE_INCOMPLETELY),
    ]
    script = [KeyboardInterrupt(), *(failure for failure, _ in failures)]
    planner = SDRImpl(rooms(), trace_path=tmp_path / "trace", verbosity=2, _components=scripted(*script))
    with pytest.raises(KeyboardInterrupt):
        planner.get_action()
    for _, status in failures:
        with pytest.raises(ActionSelectionError) as error:
            planner.get_action()
        assert error.value.status == status
    actions = executed(planner, {OPEN(A): FALSE(), OPEN(B): FALSE()})
    assert actions[-1] == "finish"
    assert actions == [line["action"] for line in lines(tmp_path / "trace") if line["event"] == "action"]


def test_a_call_during_another_one_is_refused():
    """Whether it comes from another thread or from what planning calls. The first one goes on."""
    refused: list[Callable[[], object]] = []

    class Meddler(_core.ClassicalPlanner):
        def solve(self, task, deadline):
            for call in (planner.get_action, lambda: planner.update({}), lambda: planner.metrics):
                for run in (lambda call: call(), lambda call: pool.submit(call).result()):
                    with pytest.raises(RuntimeError, match="another call"):
                        run(call)
                    refused.append(call)
            return DEFAULT_COMPONENTS.classical_planner.solve(task, deadline)

    planner = SDRImpl(rooms(), _components=DEFAULT_COMPONENTS._replace(classical_planner=Meddler()))
    with ThreadPoolExecutor(1) as pool:
        assert executed(planner, {OPEN(A): FALSE(), OPEN(B): FALSE()})[-1] == "finish"
    assert len(refused) == 6 * int(planner.metrics["classical_planner_calls"]) > 0


def at_moment(number: int, event: Callable[[], object], call: Callable[[], Any]) -> Any:
    """Makes the call and returns its result. During it, the event happens at the moment with this number, if there are
    so many: whenever a function of the engine begins or gets a result from C. There Python handles signals, and other
    threads can get their turn."""

    def look(frame: FrameType, kind: str, _: object) -> None:
        nonlocal number
        if kind in ("call", "c_return") and frame.f_code.co_filename == engine.__file__:
            number -= 1
            if number == 0:
                event()

    sys.setprofile(look)
    try:
        return call()
    finally:
        sys.setprofile(None)


def test_one_of_two_overlapping_updates_is_accepted():
    """Whenever the second one comes. They report opposite values, and the next action fits the accepted one."""

    def overlap(moment: int) -> bool:
        planner = SDRImpl(rooms())
        fluent = OPEN(planner.get_action().actual_parameters[0])
        tried, accepted = [], []

        def update(value: Any) -> None:
            tried.append(value)
            with suppress(RuntimeError, UPUsageError):
                planner.update({fluent: value})
                accepted.append(value)

        at_moment(moment, lambda: update(FALSE()), lambda: update(TRUE()))
        assert len(accepted) == 1
        assert planner.get_action().action.name == ("finish" if accepted == [TRUE()] else "unlock")
        return len(tried) == 2

    assert len([*takewhile(overlap, count(1))]) > 5


def test_a_call_can_be_repeated_whenever_ctrl_c_ends_it():

    def interrupt() -> None:
        raise KeyboardInterrupt

    def until_it_ends(call: Callable[[], Any]) -> Any:
        for moment in count(1):
            with suppress(KeyboardInterrupt):
                return at_moment(moment, interrupt, call)

    class Persistent(engine.SDRImpl):
        """Every call has to be repeated until Ctrl-C, which comes later every time, does not end it any more."""

        def get_action(self) -> Any:
            return until_it_ends(super().get_action)

        def update(self, observation: Any) -> None:
            until_it_ends(lambda: super(Persistent, self).update(observation))

    reports = {OPEN(A): FALSE(), OPEN(B): FALSE()}
    assert executed(Persistent(rooms()), reports) == executed(SDRImpl(rooms()), reports)


@pytest.fixture
def ends_before() -> Iterator[Callable[[Callable[[], object], float], bool]]:
    """Tells whether a call ends before Ctrl-C ends it, which comes after a given number of seconds."""
    is_running = False

    def interrupt(*_: object) -> None:
        if is_running:  # the signal may come late
            raise KeyboardInterrupt

    def run(call: Callable[[], object], seconds: float) -> bool:
        nonlocal is_running
        has_ended = False
        is_running = True
        try:
            signal.setitimer(signal.ITIMER_REAL, seconds)
            call()
            has_ended = True
        except KeyboardInterrupt:
            pass
        finally:
            is_running = False
        return has_ended

    handler = signal.signal(signal.SIGALRM, interrupt)
    yield run
    signal.setitimer(signal.ITIMER_REAL, 0)
    signal.signal(signal.SIGALRM, handler)


def test_an_update_that_ctrl_c_ended_can_be_repeated(ends_before):
    """Real signals come, at a moment that moves over the whole duration of a call."""
    planner = SDRImpl(counter(9))
    actions = []
    interruptions = 0
    while (action := planner.get_action()) is not None:
        actions.append(str(action))
        if not ends_before(lambda: planner.update({}), len(actions) % 100 * 1e-6):
            interruptions += 1
            planner.update({})
    assert actions == executed(SDRImpl(counter(9)), {})
    assert interruptions > 0


def test_the_time_limit_holds_for_every_call():
    with pytest.raises(ActionSelectionError) as error:
        SDRImpl(rooms(), timeout=0)
    assert (error.value.status, error.value.stage) == (Status.TIMEOUT, "grounding")
    planner = SDRImpl(endless())
    planner.timeout = 0.3  # it can take longer to make the planner
    for _ in range(2):
        with lasting(0.3), pytest.raises(ActionSelectionError) as error:
            planner.get_action()
        assert (error.value.status, error.value.stage) == (Status.TIMEOUT, "planning")


def test_a_session_goes_on_after_its_time_limit_was_raised():
    assert SDRImpl(rooms()).timeout is None
    planner = SDRImpl(rooms(), timeout=60)
    assert planner.timeout == 60
    planner.timeout = 0
    with pytest.raises(ActionSelectionError):
        planner.get_action()
    planner.timeout = 60
    look = planner.get_action()
    planner.timeout = 0
    with pytest.raises(ActionSelectionError) as error:
        planner.update({OPEN(look.actual_parameters[0]): TRUE()})
    assert (error.value.status, error.value.stage) == (Status.TIMEOUT, "planning")
    planner.timeout = 60
    first, *_, last = executed(planner, {OPEN(A): FALSE(), OPEN(B): FALSE()})
    assert (first, last) == (str(look), "finish")


def test_an_exception_for_missing_memory_does_not_keep_it_from_being_freed(monkeypatch):
    """Not even if what was built is part of a reference cycle with another exception."""
    built = []

    def fail(*_):
        large: set[Any] = set(range(3))
        built.append(weakref.ref(large))
        try:
            raise KeyError
        except KeyError as error:
            large.add(error)  # its traceback refers to this frame
            raise MemoryError from None

    monkeypatch.setattr(engine, "ground", fail)
    with pytest.raises(ActionSelectionError) as error:
        SDRImpl(rooms())
    assert error.value.status == Status.MEMOUT
    assert built[0]() is None


def test_the_time_between_calls_does_not_count():
    planner = SDRImpl(rooms(), timeout=60)
    look = planner.get_action()
    planner._work.run.deadline.start(0)
    planner.update({OPEN(look.actual_parameters[0]): TRUE()})
    planner._work.run.deadline.start(0)
    assert planner.get_action() is not None


def test_the_trace_file_online(tmp_path):
    with SDRImpl(rooms(), trace_path=tmp_path / "trace", verbosity=2) as planner:
        look = planner.get_action()
        planner.update({OPEN(look.actual_parameters[0]): TRUE()})
    assert planner._work.reporter._file.closed
    problem, plan, action, observation = lines(tmp_path / "trace")
    assert (problem["event"], plan["event"]) == ("problem", "plan")
    assert action == {"event": "action", "action": str(look)}
    is_surprise = "unlock(a)" in plan["actions"]
    assert observation == {"event": "observation", "literal": "open(a)", "as_planned": not is_surprise}


def test_engines_in_one_process_do_not_disturb_each_other():
    """Two sessions take turns with each other, with a session that always fails and with an offline planner."""
    reports = {OPEN(room): FALSE() for room in six_rooms().all_objects}
    problems = (rooms(), six_rooms())
    alone = [executed(SDRImpl(problem, random_seed=1), reports) for problem in problems]
    turns = [steps(SDRImpl(problem, random_seed=1), reports) for problem in problems]
    failing = SDRImpl(endless(), random_seed=1)
    failing.timeout = 0.3
    together: list[list[str]] = [[], []]
    for number, actions in enumerate(zip_longest(*turns)):
        for action, those_before in zip(actions, together, strict=True):
            if action is not None:
                those_before.append(action)
        if number < 3:
            with pytest.raises(ActionSelectionError):
                failing.get_action()
            assert CPORImpl().solve(six_rooms()).status == Status.SOLVED_SATISFICING
    assert together == alone


# Long histories


def test_a_history_of_thousands_of_steps_in_a_thread_with_a_small_stack():
    def run() -> None:
        problem = counter(12)
        plan, same = (CPORImpl().solve(problem).plan for _ in range(2))
        assert str(plan).count("->") == 4095
        assert hash(plan) == hash(same)
        assert plan == same == problem.normalize_plan(pickle.loads(pickle.dumps(plan)))
        assert len(executed(SDRImpl(problem), {})) == 4096
        del plan, same
        gc.collect()

    size = threading.stack_size(256 * 1024)
    with ThreadPoolExecutor(1) as pool:
        ended = pool.submit(run)
        threading.stack_size(size)
    ended.result()
