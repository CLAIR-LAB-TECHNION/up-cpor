# SPDX-License-Identifier: GPL-3.0-or-later
"""Any oneshot planner of unified-planning as the classical planner of the core."""

import logging
from collections import defaultdict
from collections.abc import Callable, Iterable
from contextlib import suppress
from math import isinf

from unified_planning.engines import (
    CompilationKind,
    Engine,
    MetaEngine,
    PlanGenerationResult,
    PlanGenerationResultStatus,
)
from unified_planning.engines.mixins import CompilerMixin, OneshotPlannerMixin
from unified_planning.environment import Environment
from unified_planning.exceptions import UPNoSuitableEngineAvailableException
from unified_planning.model import AbstractProblem, Fluent, FNode, InstantaneousAction, Object, Problem, ProblemKind
from unified_planning.model.problem_kind import basic_classical_kind
from unified_planning.model.problem_kind_versioning import LATEST_PROBLEM_KIND_VERSION
from unified_planning.plans import Plan, PlanKind, SequentialPlan

from up_cpor import _core
from up_cpor._core import ClassicalResult, ClassicalTask

Outcome = ClassicalResult.Outcome

_logger = logging.getLogger(__name__)

_COMPILATIONS = [
    ("CONDITIONAL_EFFECTS", CompilationKind.CONDITIONAL_EFFECTS_REMOVING),
    ("NEGATIVE_CONDITIONS", CompilationKind.NEGATIVE_CONDITIONS_REMOVING),
    ("DISJUNCTIVE_CONDITIONS", CompilationKind.DISJUNCTIVE_CONDITIONS_REMOVING),
]
"""The features that an exported task can have and what removes them. Removing one can bring in those below it."""

_OUTCOMES = {
    PlanGenerationResultStatus.SOLVED_SATISFICING: Outcome.PLAN,
    PlanGenerationResultStatus.SOLVED_OPTIMALLY: Outcome.PLAN,
    PlanGenerationResultStatus.UNSOLVABLE_PROVEN: Outcome.EXHAUSTED,
    PlanGenerationResultStatus.UNSOLVABLE_INCOMPLETELY: Outcome.CUT_OFF,
    PlanGenerationResultStatus.TIMEOUT: Outcome.CUT_OFF,
    PlanGenerationResultStatus.MEMOUT: Outcome.OUT_OF_MEMORY,
    PlanGenerationResultStatus.UNSUPPORTED_PROBLEM: Outcome.UNSUPPORTED,
}


def can_wrap(engine: type[Engine]) -> bool:
    """Whether WrappedPlanner accepts engines of this class: oneshot planners for classical problems, but not those of
    this package."""
    return (
        issubclass(engine, OneshotPlannerMixin) and engine.supports(basic_classical_kind) and not _is_of_package(engine)
    )


def _is_of_package(engine: type[Engine]) -> bool:
    """Whether this package defines the class, one of its bases, or the engine that it is a meta-engine over."""
    return any(base.__module__.partition(".")[0] == __package__ for base in engine.__mro__) or (
        issubclass(engine, MetaEngine) and _is_of_package(engine._engine_class)  # type: ignore[attr-defined]
    )


class WrappedPlanner(_core.ClassicalPlanner):  # type: ignore[misc]
    """Plans with an engine of a class that `can_wrap` accepts.

    What the engine does not support is removed by the compilers of `environment`. The engine is told how much time is
    left; neither it nor a compiler is interrupted when the deadline passes.
    """

    def __init__(self, engine: Engine, environment: Environment):
        super().__init__()
        assert isinstance(engine, OneshotPlannerMixin)
        self._engine = engine
        self._environment = environment
        self._compilations = [compilation for feature, compilation in _COMPILATIONS if self._lacks(feature)]
        self._type = environment.type_manager.UserType("fact")
        self._holds = Fluent("holds", environment=environment, fact=self._type)
        self._objects: list[Object] = []  # stand for the facts, whatever the task
        self._atoms: list[FNode] = []  # say of each object that its fact is true

    def solve(self, task: ClassicalTask, deadline: _core.Deadline) -> ClassicalResult:
        if set(task.goal) <= set(task.initial):
            return ClassicalResult(Outcome.PLAN)
        try:
            deadline.check()
            return self._solve(task, deadline)
        except _core.UnsupportedProblem as error:
            return ClassicalResult(Outcome.UNSUPPORTED, reason=str(error))
        except _core.Interrupted as error:
            return ClassicalResult(Outcome.INTERRUPTED, reason=str(error))
        except MemoryError:
            return ClassicalResult(Outcome.OUT_OF_MEMORY, reason=f"{self._engine.name} ran out of memory")
        except (Exception, SystemExit) as error:
            reason = f"{self._engine.name} raised {type(error).__name__}: {error}"
            return ClassicalResult(Outcome.INTERNAL_ERROR, reason=reason)

    def _solve(self, task: ClassicalTask, deadline: _core.Deadline) -> ClassicalResult:
        problem, numbers = self._export(task)
        compiled, restore = self._compile(problem)
        deadline.check()
        timeout = deadline.remaining()
        result = self._engine.solve(compiled, timeout=None if isinf(timeout) else timeout)
        for message in result.log_messages or ():
            _logger.debug("%s: %s", self._engine.name, message)
        if result.status == PlanGenerationResultStatus.TIMEOUT:
            deadline.check()
        outcome = _OUTCOMES.get(result.status, Outcome.INTERNAL_ERROR)
        if outcome != Outcome.PLAN:
            return ClassicalResult(outcome, reason=self._reason(result))
        assert result.plan is not None
        plan = restore(result.plan).convert_to(PlanKind.SEQUENTIAL_PLAN, problem)
        assert isinstance(plan, SequentialPlan)
        return ClassicalResult(outcome, [numbers[instance.action.name] for instance in plan.actions])

    def _reason(self, result: PlanGenerationResult) -> str:
        """The status and the last line that the engine logged."""
        lines = [line for message in result.log_messages or () for line in message.message.splitlines() if line.strip()]
        return ": ".join([self._engine.name, result.status.name, *lines[-1:]])

    def _export(self, task: ClassicalTask) -> tuple[Problem, dict[str, int]]:
        """The task as a problem, and the numbers of the operators by the names of the actions.

        An operator without effects has no action.
        """
        for number in range(len(self._objects), task.facts):
            self._objects.append(Object(f"f{number}", self._type, self._environment))
            self._atoms.append(self._holds(self._objects[number]))
        problem = Problem("task", self._environment)
        problem.add_fluent(self._holds, default_initial_value=False)
        problem.add_objects(self._objects[: task.facts])
        for fact in task.initial:
            problem.set_initial_value(self._atoms[fact], True)
        for fact in task.goal:
            problem.add_goal(self._atoms[fact])
        numbers = {}
        for number, operator in enumerate(task.operators):
            action = self._action(f"o{number}", operator)
            if action.effects:
                problem.add_action(action)
                numbers[action.name] = number
        return problem, numbers

    def _action(self, name: str, operator: ClassicalTask.Operator) -> InstantaneousAction:
        """The operator as an action whose effects never contradict each other: it deletes a fact only if no effect adds
        it at the same time."""
        manager = self._environment.expression_manager
        action = InstantaneousAction(name, _env=self._environment)
        precondition = set(operator.precondition)
        for atom in self._atoms_of(precondition):
            action.add_precondition(atom)
        effects = [(set(effect.condition) - precondition, effect.add, effect.delete) for effect in operator.effects]
        adding = defaultdict(list)  # the conditions of the effects that add a fact
        for condition, added, _ in effects:
            for fact in added:
                adding[fact].append(condition)
                action.add_effect(self._atoms[fact], True, manager.And(self._atoms_of(condition)))
        for condition, _, deleted in effects:
            for fact in deleted:
                rests = [other - condition for other in adding[fact]]
                if all(rests):  # otherwise an effect adds the fact whenever this one deletes it
                    not_added = [manager.Or([manager.Not(atom) for atom in self._atoms_of(rest)]) for rest in rests]
                    action.add_effect(self._atoms[fact], False, manager.And(*self._atoms_of(condition), *not_added))
        return action

    def _atoms_of(self, facts: Iterable[int]) -> list[FNode]:
        return [self._atoms[fact] for fact in sorted(facts)]

    def _compile(self, problem: Problem) -> tuple[AbstractProblem, Callable[[Plan], Plan]]:
        """The problem without the features that the engine lacks, and what makes its plans plans of `problem`.

        Raises UnsupportedProblem if there are no compilers for all of them.
        """
        kind = problem.kind
        if self._engine.supports(kind):
            return problem, lambda plan: plan
        with suppress(UPNoSuitableEngineAvailableException):
            compiler = self._environment.factory.Compiler(problem_kind=kind, compilation_kinds=self._compilations)
            assert isinstance(compiler, CompilerMixin)
            compiled = compiler.compile(problem)
            assert compiled.problem is not None and compiled.plan_back_conversion is not None
            kind = compiled.problem.kind
            if self._engine.supports(kind):
                return compiled.problem, compiled.plan_back_conversion
        lacking = [feature for feature in sorted(kind.features) if self._lacks(feature)]
        raise _core.UnsupportedProblem(f"{self._engine.name} does not support {', '.join(lacking)}")

    def _lacks(self, feature: str) -> bool:
        return not self._engine.supports(ProblemKind({feature}, version=LATEST_PROBLEM_KIND_VERSION))
