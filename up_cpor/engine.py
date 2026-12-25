"""unified-planning engines backed by the native CPOR/SDR engine.

* ``CPORImpl`` ("CPORPlanning"): offline -- returns a complete contingent plan tree.
* ``SDRImpl`` ("SDRPlanning"): online -- one action at a time, then an observation.
* ``CPORMetaEngineImpl`` ("MetaCPORPlanning[<planner>]"): the CPOR planner under
  the meta-engine name pattern.
"""
from typing import Callable, Dict, IO, Optional, Type

import unified_planning as up
import unified_planning.engines.mixins as mixins
from unified_planning.engines import Credits, Engine, MetaEngine
from unified_planning.engines.mixins.action_selector import ActionSelectorMixin
from unified_planning.engines.mixins.compiler import CompilationKind
from unified_planning.engines.results import PlanGenerationResult, PlanGenerationResultStatus
from unified_planning.model import AbstractProblem, ProblemKind
from unified_planning.model.contingent.contingent_problem import ContingentProblem
from unified_planning.plans import ContingentPlan

from up_cpor import native_api


def _coerce_random_seed(random_seed: Optional[int]) -> Optional[int]:
    return None if random_seed is None else int(random_seed)


CPORCredits = None

SDRCredits = Credits(
    'SDR',
    'Guy Shani',
    'shanigu@bgu.ac.il',
    'https://github.com/shanigu',
    '',
    'SDR is an online contingent replanner.\n'
    'It provides one action at a time, and then awaits to receive an observation from the environment.',
    'SDR operates by compiling a contingent problem into a classical problem, representing only some of the partial knowledge that the agent has.\n'
    'The classical problem is then solved. If an action is not applicable, due to the partial information, SDR modifies the classical problem and replans.\n'
    'Complete information can be found at the following paper: Replanning in Domains with Partial Information and Sensing Actions, Brafman and Shani, JAIR, 2012.'
)

MetaCPORCredits = Credits(
    'Contingent Planning Algorithms',
    'Guy Shani',
    'shanigu@bgu.ac.il',
    'https://github.com/shanigu',
    '',
    'Algorithms for offline and online decision making under partial observability and sensing actions',
    'This package provides a Python API to the algorithms developed by the group of Guy Shani and Ronen Brafman at the Ben Gurion university.\n'
    'Contingent planning under partial observation and sensing actions models domains where a single agent must make decisions, while some information is unknown, and sensing actions can provide useful information for deciding which actions to execute.\n'
    'The package contains CPOR, an offline planner that computes complete plan trees, and SDR, an online planner that interleaves planning and execution.'
)


def _cpor_supported_kind() -> ProblemKind:
    kind = ProblemKind()
    kind.set_problem_class('CONTINGENT')
    kind.set_problem_class("ACTION_BASED")
    kind.set_conditions_kind("NEGATIVE_CONDITIONS")
    kind.set_conditions_kind("DISJUNCTIVE_CONDITIONS")
    kind.set_conditions_kind("EQUALITIES")
    kind.set_conditions_kind("UNIVERSAL_CONDITIONS")
    kind.set_effects_kind("CONDITIONAL_EFFECTS")
    kind.set_effects_kind("FORALL_EFFECTS")
    kind.set_typing('FLAT_TYPING')
    kind.set_typing('HIERARCHICAL_TYPING')
    return kind


def _solve_offline(problem: ContingentProblem, engine_name: str, use_cpor_loop: bool = True) -> PlanGenerationResult:
    from up_cpor.problem_grounder import EMPTY_PLAN, run_my_grounder_and_solve

    root_node = run_my_grounder_and_solve(problem, use_cpor_loop=use_cpor_loop)
    if root_node is EMPTY_PLAN:
        return PlanGenerationResult(PlanGenerationResultStatus.SOLVED_SATISFICING, ContingentPlan(None, problem.environment), engine_name)
    if not root_node:
        # The search is incomplete, so failing to find a plan doesn't prove there is none.
        return PlanGenerationResult(PlanGenerationResultStatus.UNSOLVABLE_INCOMPLETELY, None, engine_name)
    return PlanGenerationResult(PlanGenerationResultStatus.SOLVED_SATISFICING, ContingentPlan(root_node), engine_name)


class CPORImpl(Engine, mixins.OneshotPlannerMixin):
    """Offline contingent planner: builds a plan tree that reaches the goal in every possible world.

    ``use_cpor_loop`` selects the algorithm: the CPOR loop (default) or the
    exhaustive AND/OR search alone.
    """

    def __init__(self, bOnline=False, random_seed: Optional[int] = None, use_cpor_loop: bool = True, **options):
        up.engines.Engine.__init__(self)
        mixins.OneshotPlannerMixin.__init__(self)
        self.bOnline = bOnline
        self._skip_checks = False
        self.random_seed = _coerce_random_seed(random_seed)
        self.use_cpor_loop = use_cpor_loop

    @property
    def name(self) -> str:
        return "CPORPlanning"

    @staticmethod
    def supports_compilation(compilation_kind: CompilationKind) -> bool:
        return compilation_kind == CompilationKind.GROUNDING

    @staticmethod
    def supported_kind():
        return _cpor_supported_kind()

    @staticmethod
    def supports(problem_kind):
        return problem_kind <= CPORImpl.supported_kind()

    @staticmethod
    def get_credits(**kwargs) -> Optional["Credits"]:
        return CPORCredits

    def _solve(self,
               problem: AbstractProblem,
               heuristic: Optional[Callable[["up.model.state.State"], Optional[float]]] = None,
               timeout: Optional[float] = None,
               output_stream: Optional[IO[str]] = None,
               ) -> PlanGenerationResult:
        assert isinstance(problem, ContingentProblem)
        return _solve_offline(problem, self.name, self.use_cpor_loop)

    def destroy(self):
        pass


class SDRImpl(Engine, ActionSelectorMixin):
    """Online SDR planner (UP ``ActionSelector``): ``get_action()`` then ``update(observation)``."""

    def __init__(self, problem: AbstractProblem, random_seed: Optional[int] = None, **options):
        up.engines.Engine.__init__(self)
        self._skip_checks = False
        self.random_seed = _coerce_random_seed(random_seed)
        ActionSelectorMixin.__init__(self, problem)
        assert isinstance(problem, ContingentProblem)

        from up_cpor.problem_grounder import UpCporConverter

        self._converter = UpCporConverter()
        self._converter.generate_native_problem(problem)
        native_api.sdr_session_init()

    @property
    def name(self) -> str:
        return "SDRPlanning"

    @staticmethod
    def supports_compilation(compilation_kind: CompilationKind) -> bool:
        return compilation_kind == CompilationKind.GROUNDING

    @staticmethod
    def supported_kind():
        return _cpor_supported_kind()

    @staticmethod
    def supports(problem_kind):
        return problem_kind <= SDRImpl.supported_kind()

    @staticmethod
    def get_credits(**kwargs) -> Optional["Credits"]:
        return SDRCredits

    def _get_action(self) -> Optional["up.plans.ActionInstance"]:
        """The next action, or None when there is nothing left to do (goal reached or failure)."""
        action_id = native_api.sdr_get_next_action()
        if action_id < 0:
            return None
        return self._converter.action_id_to_up_action[action_id]

    def _update(self, observation: Dict["up.model.FNode", "up.model.FNode"]):
        """Feed back the observation of the action just executed.

        A classical action yields an empty observation (the engine already
        applied its effects when it chose the action); a sensing action
        observes exactly one fluent.
        """
        if not observation:
            return
        observed_value = next(iter(observation.values()))
        native_api.sdr_apply_observation(observed_value.is_true())

    def destroy(self):
        native_api.sdr_session_destroy()


class CPORMetaEngineImpl(MetaEngine, mixins.OneshotPlannerMixin):
    """The CPOR planner under the ``MetaCPORPlanning[<classical planner>]`` name.

    The wrapped classical planner is checked for compatibility, but planning
    uses the engine's built-in classical planner (FF), so the choice of
    ``<classical planner>`` does not change the result.
    """

    def __init__(self, *args, random_seed: Optional[int] = None, **kwargs):
        self.random_seed = _coerce_random_seed(random_seed)
        kwargs.pop("random_seed", None)
        MetaEngine.__init__(self, *args, **kwargs)
        mixins.OneshotPlannerMixin.__init__(self)

    @property
    def name(self) -> str:
        return f"CPORPlanning[{self.engine.name}]"

    @staticmethod
    def is_compatible_engine(engine: Type[Engine]) -> bool:
        return engine.is_oneshot_planner() and engine.supports(ProblemKind({"ACTION_BASED"}))  # type: ignore

    @staticmethod
    def _supported_kind(engine: Type[Engine]) -> ProblemKind:
        return CPORImpl.supported_kind().union(engine.supported_kind())

    @staticmethod
    def _supports(problem_kind: ProblemKind, engine: Type[Engine]) -> bool:
        return problem_kind <= CPORMetaEngineImpl._supported_kind(engine)

    @staticmethod
    def get_credits(**kwargs) -> Optional["Credits"]:
        return MetaCPORCredits

    def _solve(self,
               problem: AbstractProblem,
               heuristic: Optional[Callable[["up.model.state.State"], Optional[float]]] = None,
               timeout: Optional[float] = None,
               output_stream: Optional[IO[str]] = None,
               ) -> PlanGenerationResult:
        assert isinstance(problem, ContingentProblem)
        assert isinstance(self.engine, mixins.OneshotPlannerMixin)
        if not self._supports(problem.kind, self.engine):
            return PlanGenerationResult(PlanGenerationResultStatus.UNSUPPORTED_PROBLEM, None, self.name)
        return _solve_offline(problem, self.name)

    def destroy(self):
        pass
