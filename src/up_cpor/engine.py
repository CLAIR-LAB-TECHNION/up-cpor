# SPDX-License-Identifier: GPL-3.0-or-later
"""The planners as engines of unified-planning: `CPORImpl` plans offline, `SDRImpl` online, both with the classical
planner FF. `CPORMetaEngineImpl` and `SDRMetaEngineImpl` do the same with any classical planner of unified-planning.

Every way to fail has a status of unified-planning. `solve()` returns it, the online engine raises it in an
`ActionSelectionError`:

* UNSOLVABLE_INCOMPLETELY: at some point the classical planner found no plan, or does not support its classical problem;
* TIMEOUT: the time limit was reached;
* MEMOUT: the memory was exhausted, here or in the classical planner;
* UNSUPPORTED_PROBLEM: the given problem uses something that cannot be handled, or no initial state is possible;
* INTERNAL_ERROR: anything else.
"""

import gc
import json
import logging
import time
from abc import abstractmethod
from collections import defaultdict
from collections.abc import Callable, Iterator, Mapping
from contextlib import contextmanager, suppress
from copy import copy
from dataclasses import dataclass, fields
from math import inf
from os import PathLike
from pathlib import Path
from sys import float_info
from typing import IO, Any, NamedTuple, Self, TypeVar
from warnings import warn

from unified_planning.engines import Credits, Engine, MetaEngine, PlanGenerationResult
from unified_planning.engines import PlanGenerationResultStatus as Status
from unified_planning.engines.mixins.action_selector import ActionSelectorMixin
from unified_planning.engines.mixins.oneshot_planner import OneshotPlannerMixin, OptimalityGuarantee
from unified_planning.engines.results import LogLevel, LogMessage
from unified_planning.environment import Environment
from unified_planning.exceptions import UPException, UPUsageError
from unified_planning.model import AbstractProblem, FNode, ProblemKind, State
from unified_planning.plans import ActionInstance, ContingentPlan, Plan

from up_cpor import CREDITS, _core, dump
from up_cpor.grounding import SUPPORTED_KIND, GroundProblem, ground, observed_value
from up_cpor.plan import contingent_plan
from up_cpor.wrapped_planner import WrappedPlanner, can_wrap

T = TypeVar("T")

logger = logging.getLogger(__name__)

SAMPLERS: dict[str, Callable[[_core.Problem], _core.Sampler]] = {
    "random": _core.RandomSampler,
    "diverse": _core.DiverseSampler,
}


@dataclass(frozen=True, kw_only=True)
class Parameters:
    """The parameters of all engines."""

    random_seed: int = 0
    """Decides every random choice: the same seed gives the same plan."""
    sample_size: int = 2
    """For how many possible worlds a plan is made first. Worlds in which it then fails are added to them."""
    sampler: str = "random"
    """How these worlds are chosen: "random", or "diverse" for worlds that differ from each other."""
    verbosity: int = 0
    """What is reported to the logger `up_cpor` and to the output stream while planning: 1 the classical plans and why
    they are replaced, 2 also the branches and the parts of the plan that are reused, 3 also all questions about what
    is known."""
    trace_path: str | PathLike[str] | None = None
    """A file for the same reports and the ground problem, with one JSON object per line. An offline engine adds the
    plan graph, which is unfinished if the classical planner found no plan."""

    def __post_init__(self) -> None:
        self._require("random_seed", _is_integer(self.random_seed, 0, 2**64 - 1), "an integer from 0 to 2**64 - 1")
        self._require("sample_size", _is_integer(self.sample_size, 1, 2**31 - 1), "a positive integer")
        is_sampler = isinstance(self.sampler, str) and self.sampler in SAMPLERS
        self._require("sampler", is_sampler, f"one of {', '.join(SAMPLERS)}")
        self._require("verbosity", _is_integer(self.verbosity, 0, 3), "0, 1, 2 or 3")
        self._require("trace_path", isinstance(self.trace_path, str | PathLike | None), "a path")

    def _require(self, name: str, is_valid: bool, expected: str) -> None:
        if not is_valid:
            raise UPUsageError(f"{name} must be {expected}, not {getattr(self, name)!r}")

    @classmethod
    def of(cls, given: Mapping[str, Any]) -> Self:
        known = [f.name for f in fields(cls)]
        if unknown := given.keys() - known:
            raise UPUsageError(f"unknown parameters: {', '.join(sorted(unknown))}; there are {', '.join(known)}")
        return cls(**given)

    @classmethod
    def split(cls, given: Mapping[str, Any]) -> tuple[Self, dict[str, Any]]:
        """The parameters among those given, and the others."""
        own = {f.name for f in fields(cls)}
        others = {name: value for name, value in given.items() if name not in own}
        return cls.of({name: value for name, value in given.items() if name in own}), others


@dataclass(frozen=True, kw_only=True)
class OfflineParameters(Parameters):
    """The parameters of the engines that plan offline."""

    reuse: bool = True
    """Whether a branch may go on with a part of the plan that was made for another branch."""

    def __post_init__(self) -> None:
        super().__post_init__()
        self._require("reuse", isinstance(self.reuse, bool), "True or False")


@dataclass(frozen=True, kw_only=True)
class OnlineParameters(Parameters):
    """The parameters of the engines that plan online."""

    timeout: float | None = None
    """The time limit in seconds of every call, also of the one that creates the engine."""

    def __post_init__(self) -> None:
        super().__post_init__()
        _check_timeout(self.timeout)


def _is_integer(value: object, least: int, greatest: int) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and least <= value <= greatest


def _check_timeout(timeout: object) -> None:
    if timeout is None:
        return
    if (
        isinstance(timeout, bool)
        or not isinstance(timeout, int | float)
        or not (0 <= timeout <= float_info.max or timeout == inf)  # an int can be larger than any float
    ):
        raise UPUsageError(f"timeout must be a number of seconds, not {timeout!r}")


class Components(NamedTuple):
    """The replaceable parts of the planners."""

    classical_planner: _core.ClassicalPlanner
    initial_belief: Callable[[_core.Problem, _core.Run], _core.Belief]


DEFAULT_COMPONENTS = Components(
    _core.FfProcessPlanner(str(Path(_core.__file__).with_name("up-cpor-ff"))), _core.RegressionBelief
)


class _Reporter:
    """Passes on what happens in a solve: to the log, to a stream of the caller and to the trace file.

    A report that cannot be written raises an exception, which ends the solve.
    """

    def __init__(self, stream: IO[str] | None):
        self._stream = stream
        self._file: IO[str] | None = None

    def open(self, trace_path: str | PathLike[str]) -> None:
        self._file = open(trace_path, "w", buffering=1)  # noqa: SIM115

    def close(self) -> None:
        """Never raises: it follows every solve, also one that ends because the file cannot be written."""
        if self._file:
            try:
                self._file.close()
            except OSError as error:
                logger.error("the trace file is not complete: %s", error)

    def __call__(self, event: _core.TraceEvent) -> None:
        is_plan = event.level == _core.TraceLevel.PLANS
        self.say(f"{event.name} {event.values}", logging.INFO if is_plan else logging.DEBUG)
        self.record(event.name, lambda: event.values)

    def say(self, text: str, level: int = logging.INFO) -> None:
        logger.log(level, "%s", text)
        if self._stream:
            self._stream.write(f"{text}\n")

    def record(self, event: str, values: Callable[[], dict[str, Any]]) -> None:
        """Writes to the trace file only. The values are not computed if there is none."""
        if self._file:
            self._file.write(json.dumps({"event": event} | values()) + "\n")


class _Work:
    """One solve or one online session: the stage it is in and what the stages took."""

    problem: GroundProblem

    def __init__(self, parameters: Parameters, stream: IO[str] | None = None):
        self._parameters = parameters
        self.reporter = _Reporter(stream)
        self.run = _core.Run(parameters.random_seed, _core.TraceLevel(parameters.verbosity), self.reporter)
        self.deadline = self.run.deadline
        self.counts: dict[str, int] = {}
        self.stage = ""
        self._seconds: defaultdict[str, float] = defaultdict(float)

    def __enter__(self) -> Self:
        return self

    def __exit__(self, *exception: object) -> None:
        self.reporter.close()

    def during(self, stage: str, task: Callable[[], T]) -> T:
        """What the task returns, which is a part of the stage.

        If it runs out of memory, all that it has built is freed here, before the exception leaves a `with` statement:
        without memory, that may never end, https://github.com/python/cpython/issues/134163.
        """
        self.stage = stage
        start = time.perf_counter()
        try:
            return task()
        except MemoryError as error:
            error.__traceback__ = error.__context__ = None
            gc.collect()  # exceptions on the way here can be part of reference cycles
            _core.release_memory()  # the next call may need it to start the classical planner
            raise
        finally:
            self._seconds[stage] += time.perf_counter() - start

    def prepare(
        self, problem: AbstractProblem, components_for: Callable[[Environment], Components]
    ) -> tuple[_core.OnlinePlanner, _core.Belief]:
        """Grounds the problem. Returns the planner for it and what is known at the start."""
        self.during("grounding", lambda: self._ground(problem))
        return self.during("planning", lambda: self._planner_and_belief(components_for(problem.environment)))

    def _ground(self, problem: AbstractProblem) -> None:
        if self._parameters.trace_path is not None:
            self.reporter.open(self._parameters.trace_path)
        self.problem = ground(problem, self.deadline)
        self.counts |= {"facts": len(self.problem.fluents), "actions": len(self.problem.actions)}
        self.reporter.record("problem", lambda: dump.problem(self.problem.core, self.deadline))

    def _planner_and_belief(self, components: Components) -> tuple[_core.OnlinePlanner, _core.Belief]:
        core = self.problem.core
        sampler = SAMPLERS[self._parameters.sampler](core)
        planner = _core.OnlinePlanner(
            core, components.classical_planner, sampler, self._parameters.sample_size, self.run
        )
        return planner, components.initial_belief(core, self.run)

    def record_graph(self, graph: _core.PlanGraph) -> None:
        self.reporter.record("plan_graph", lambda: dump.plan_graph(self.problem.core, graph, self.deadline))

    def metrics(self) -> dict[str, str]:
        seconds = dict(self._seconds) | self.run.seconds
        calls = {f"{name}_calls" if name in seconds else name: count for name, count in self.run.counts.items()}
        numbers = {name: str(count) for name, count in (self.counts | calls).items()}
        return numbers | {f"{name}_seconds": f"{duration:.6f}" for name, duration in seconds.items()}


def _explain(error: Exception) -> tuple[Status, str]:
    """The status and the reason that an exception stands for."""
    match error:
        case _core.Interrupted():
            return Status.TIMEOUT, "the time limit was reached"
        case MemoryError():
            return Status.MEMOUT, "the memory is exhausted"
        case _core.UnsupportedProblem():
            return Status.UNSUPPORTED_PROBLEM, str(error)
        case _core.PlanningFailure(outcome=_core.ClassicalResult.Outcome.EXHAUSTED):
            meaning = "the problem has no solution, or the plan led into a dead end; the planner cannot tell which"
            return Status.UNSOLVABLE_INCOMPLETELY, f"{error}: {meaning}"
        case _core.PlanningFailure(outcome=_core.ClassicalResult.Outcome.UNSUPPORTED):
            meaning = "this is about a classical problem that was made from the given one, which is supported"
            return Status.UNSOLVABLE_INCOMPLETELY, f"{error}: {meaning}"
        case _core.PlanningFailure(outcome=_core.ClassicalResult.Outcome.INTERNAL_ERROR):
            return Status.INTERNAL_ERROR, str(error)
        case _core.PlanningFailure():
            return Status.UNSOLVABLE_INCOMPLETELY, str(error)
        case _:
            return Status.INTERNAL_ERROR, f"{type(error).__name__}: {error}"


class _ContingentPlanner:
    """What the engines say about themselves."""

    @property
    @abstractmethod
    def name(self) -> str:
        """The name of the engine."""

    @staticmethod
    def supported_kind() -> ProblemKind:
        return SUPPORTED_KIND.clone()

    @staticmethod
    def supports(problem_kind: ProblemKind) -> bool:
        return bool(problem_kind <= SUPPORTED_KIND)

    @staticmethod
    def get_credits(**kwargs: Any) -> Credits:
        return CREDITS


class _OfflinePlanner(_ContingentPlanner, OneshotPlannerMixin):
    """The planner CPOR, with any classical planner, as a oneshot planner."""

    _parameters: OfflineParameters

    def _start(self) -> None:
        OneshotPlannerMixin.__init__(self)
        self.error_on_failed_checks = False  # solve() has a status for a problem that is not supported

    @abstractmethod
    def _components_for(self, environment: Environment) -> Components:
        """The replaceable parts for a problem of `environment`."""

    @staticmethod
    def satisfies(optimality_guarantee: OptimalityGuarantee) -> bool:
        return optimality_guarantee == OptimalityGuarantee.SATISFICING

    def _solve(
        self,
        problem: AbstractProblem,
        heuristic: Callable[[State], float | None] | None = None,
        timeout: float | None = None,
        output_stream: IO[str] | None = None,
    ) -> PlanGenerationResult:
        return self._solve_with_params(problem, heuristic, timeout, output_stream)

    def _solve_with_params(
        self,
        problem: AbstractProblem,
        heuristic: Callable[[State], float | None] | None = None,
        timeout: float | None = None,
        output_stream: IO[str] | None = None,
        warm_start_plan: Plan | None = None,
        **kwargs: Any,
    ) -> PlanGenerationResult:
        if kwargs:
            raise UPUsageError(f"solve() has no parameters {', '.join(kwargs)}")
        _check_timeout(timeout)
        for name, value in (("heuristic", heuristic), ("warm_start_plan", warm_start_plan)):
            if value is not None:
                warn(f"{self.name} ignores {name}", stacklevel=3)
        try:
            work = _Work(self._parameters, output_stream)
        except Exception as error:
            status, reason = _explain(error)
            return PlanGenerationResult(status, None, self.name, log_messages=[LogMessage(LogLevel.ERROR, reason)])
        with work:
            try:
                work.deadline.start(timeout)
                plan = self._plan(problem, work)
                status = Status.SOLVED_SATISFICING
                metrics = work.metrics()
                message = (
                    f"a plan with {metrics['nodes']} nodes, after {metrics.get('classical_planner_calls', 0)} classical"
                    f" plans; {metrics.get('reuse', 0)} branches go on with a part that was made for another one"
                )
                work.reporter.say(f"{status.name}: {message}")
                return PlanGenerationResult(status, plan, self.name, metrics, [LogMessage(LogLevel.INFO, message)])
            except Exception as error:
                status, reason = _explain(error)
                if status == Status.INTERNAL_ERROR:
                    logger.error("%s", reason, exc_info=error)
            metrics = work.metrics() | {"stage": work.stage, "reason": reason}
            message = f"{work.stage} ended after {work.deadline.elapsed():.1f} s: {reason}"
            with suppress(Exception):  # the output stream may be what failed
                work.reporter.say(f"{status.name}: {message}")
            return PlanGenerationResult(status, None, self.name, metrics, [LogMessage(LogLevel.ERROR, message)])

    def _plan(self, problem: AbstractProblem, work: _Work) -> ContingentPlan:
        planner, belief = work.prepare(problem, self._components_for)

        def search() -> _core.PlanGraph:
            cpor = _core.CporPlanner(planner, belief, reuse=self._parameters.reuse)
            graph = cpor.graph
            try:
                cpor.solve()
            except _core.PlanningFailure:
                work.record_graph(graph)
                raise
            finally:
                work.counts["nodes"] = len(graph)
            return graph

        graph = work.during("planning", search)

        def export() -> ContingentPlan:
            work.record_graph(graph)
            return contingent_plan(graph, work.problem, work.deadline)

        return work.during("export", export)


class ActionSelectionError(UPException):
    """An online engine could not do what it was asked. It is as it was before the call, which can be repeated."""

    def __init__(self, status: Status, stage: str, reason: str):
        super().__init__(status, stage, reason)
        self.status = status
        self.stage = stage
        self.reason = reason

    def __str__(self) -> str:
        return f"{self.status.name}: {self.stage} ended: {self.reason}"


class _OnlinePlanner(_ContingentPlanner, ActionSelectorMixin):
    """The planner SDR, with any classical planner, as an action selector.

    `get_action()` returns None once the goal is known to hold. Its answer stays the same until `update()` was told what
    the action reported: the observed fluent with its value after a sensing action, `{}` after any other one. Both raise
    an ActionSelectionError if they fail, and `update()` a UPUsageError for a report that does not fit the action.

    A planner takes one call at a time. Until it has ended, another one raises a RuntimeError, also for the metrics.
    """

    _timeout: float | None
    _work: _Work
    _session: _core.SdrSession

    def _start(
        self,
        problem: AbstractProblem,
        error_on_failed_checks: bool,
        parameters: OnlineParameters,
        components_for: Callable[[Environment], Components],
    ) -> None:
        self.error_on_failed_checks = error_on_failed_checks
        self._timeout = parameters.timeout
        self._work = _Work(parameters)
        try:
            ActionSelectorMixin.__init__(self, problem)  # may raise, if the problem is not supported
            with self._call():
                planner, belief = self._work.prepare(problem, components_for)
                self._session = self._work.during("planning", lambda: _core.SdrSession(planner, belief))
        except BaseException:
            self._work.reporter.close()
            raise

    @property
    def timeout(self) -> float | None:
        """At first that of the parameters. It may be changed between calls."""
        return self._timeout

    @timeout.setter
    def timeout(self, seconds: float | None) -> None:
        _check_timeout(seconds)
        self._timeout = seconds

    @property
    def metrics(self) -> dict[str, str]:
        """Counters and timers of all calls so far."""
        return self._work.metrics()

    def _get_action(self) -> ActionInstance | None:  # type: ignore[override]
        with self._work.run.use(), self._call():
            action = self._work.during("planning", self._session.next_action)
        return None if action is None else self._work.problem.actions[action]

    def _update(self, observation: Mapping[FNode, FNode]) -> None:
        def updated() -> _core.SdrSession:
            value = observed_value(self._work.problem.actions[given], observation)
            session = copy(self._session)
            session.update(value)
            return session

        use = self._work.run.use()
        try:
            given = self._session.given
            if given is None:
                raise UPUsageError("update() reports on the action that get_action() has given, but there is none")
            with self._call(UPUsageError):  # for a report that does not fit
                session = self._work.during("planning", updated)
            self._session = session  # the last step, so that Ctrl-C before it changes nothing
        finally:
            del use  # this ends it; a `with` block would end it by a call, and Ctrl-C can come after every call

    @contextmanager
    def _call(self, *mistakes: type[Exception]) -> Iterator[None]:
        """Limits the time of a call and says in the words of unified-planning why it failed. `mistakes` are errors of
        the caller, which are passed on."""
        self._work.deadline.start(self._timeout)
        try:
            yield
        except mistakes:
            raise
        except Exception as error:
            status, reason = _explain(error)
            raise ActionSelectionError(status, self._work.stage, reason) from error

    def destroy(self) -> None:
        self._work.reporter.close()


class CPORImpl(_OfflinePlanner, Engine):
    """The offline planner CPOR over the classical planner FF. Its parameters are those of OfflineParameters."""

    name = "CPORPlanning"

    def __init__(self, *, _components: Components = DEFAULT_COMPONENTS, **parameters: Any):
        Engine.__init__(self)
        self._parameters = OfflineParameters.of(parameters)
        self._components = _components
        self._start()

    def _components_for(self, environment: Environment) -> Components:
        return self._components


class SDRImpl(_OnlinePlanner, Engine):
    """The online planner SDR over the classical planner FF. Its parameters are those of OnlineParameters."""

    name = "SDRPlanning"

    def __init__(
        self,
        problem: AbstractProblem,
        error_on_failed_checks: bool = False,
        *,
        _components: Components = DEFAULT_COMPONENTS,
        **parameters: Any,
    ):
        Engine.__init__(self)
        self._start(problem, error_on_failed_checks, OnlineParameters.of(parameters), lambda _: _components)


class _OverAnyEngine(MetaEngine):
    """The part of a meta-engine that does not depend on whether it plans offline or online."""

    _name: str

    def __init__(self, start: Callable[[], None], /, **parameters: Any):
        """Makes the wrapped engine with these parameters. If `start` then fails, destroys it: nobody else can."""
        MetaEngine.__init__(self, **parameters)
        try:
            start()
        except BaseException:
            self.engine.destroy()
            raise

    @property
    def name(self) -> str:
        return f"{self._name}[{self.engine.name}]"

    @staticmethod
    def is_compatible_engine(engine: type[Engine]) -> bool:
        return can_wrap(engine)

    @staticmethod
    def get_credits(**kwargs: Any) -> Credits:
        return _ContingentPlanner.get_credits()

    @staticmethod
    def _supported_kind(engine: type[Engine]) -> ProblemKind:
        return _ContingentPlanner.supported_kind()

    @staticmethod
    def _supports(problem_kind: ProblemKind, engine: type[Engine]) -> bool:
        return _ContingentPlanner.supports(problem_kind)

    def _components_for(self, environment: Environment) -> Components:
        return DEFAULT_COMPONENTS._replace(classical_planner=WrappedPlanner(self.engine, environment))


class CPORMetaEngineImpl(_OverAnyEngine, _OfflinePlanner):
    """The offline planner CPOR over a classical planner of unified-planning.

    Its parameters are those of OfflineParameters; all others go to the classical planner.
    """

    _name = "MetaCPORPlanning"

    def __init__(self, **parameters: Any):
        self._parameters, others = OfflineParameters.split(parameters)
        super().__init__(self._start, **others)

    def destroy(self) -> None:
        self.engine.destroy()


class SDRMetaEngineImpl(_OverAnyEngine, _OnlinePlanner):
    """The online planner SDR over a classical planner of unified-planning.

    Its parameters are those of OnlineParameters; all others go to the classical planner.
    """

    _name = "MetaSDRPlanning"

    def __init__(self, problem: AbstractProblem, error_on_failed_checks: bool = False, **parameters: Any):
        own, others = OnlineParameters.split(parameters)
        super().__init__(
            lambda: self._start(problem, error_on_failed_checks, own, self._components_for),
            **others,
        )

    def destroy(self) -> None:
        _OnlinePlanner.destroy(self)
        self.engine.destroy()
