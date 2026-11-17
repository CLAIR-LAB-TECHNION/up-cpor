"""A native execution environment ("SDR Engine - with SDR Simulated Environment" in the README).

``SDRSimulator`` plays the environment: it picks one hidden world consistent
with the problem's initial constraints (oneofs and or-constraints) and applies
actions to it in the native engine. It is the counterpart of the planner's own
session (``SDRImpl``): the planner tracks what it *believes*, the simulator
holds what is actually *true*, as with unified-planning's
``SimulatedExecutionEnvironment``.
"""
from __future__ import annotations

from typing import Dict, Optional, Tuple

import unified_planning as up
from unified_planning.exceptions import UPUsageError
from unified_planning.model.contingent import ExecutionEnvironment
from unified_planning.model.contingent.sensing_action import SensingAction
from unified_planning.model.walkers import Substituter

from up_cpor import native_api


class SDRSimulator(ExecutionEnvironment):
    """Execution environment over one hidden world chosen by the native engine.

    ``apply`` raises ``UPUsageError`` for an inapplicable action (as UP's
    simulated environment does) and returns the observation of a sensing
    action; ``is_goal_reached`` evaluates the goal in the hidden world.

    ``random_seed`` is accepted for interface compatibility; the world is
    chosen deterministically.
    """

    def __init__(
        self,
        problem: "up.model.contingent.contingent_problem.ContingentProblem",
        random_seed: Optional[int] = None,
    ):
        super().__init__(problem)
        self.problem = problem
        self.random_seed = random_seed

        from up_cpor.problem_grounder import UpCporConverter

        # Grounding is deterministic, so loading the problem again leaves an
        # SDR session started on the same problem consistent.
        self._converter = UpCporConverter()
        self._converter.generate_native_problem(problem)
        self._substituter = Substituter(problem.environment)
        self._em = problem.environment.expression_manager

        # Actions are matched by name and parameters, so instances created by
        # another converter (e.g. the planner's) are recognised.
        self._action_key_to_id: Dict[Tuple[str, Tuple[str, ...]], int] = {
            self._action_key(instance): action_id
            for action_id, instance in self._converter.action_id_to_up_action.items()
        }

        if not native_api.sim_session_init():
            raise UPUsageError(
                "SDRSimulator: no world satisfies the problem's initial constraints."
            )

    @staticmethod
    def _action_key(action: "up.plans.ActionInstance") -> Tuple[str, Tuple[str, ...]]:
        return (
            action.action.name,
            tuple(str(p) for p in action.actual_parameters),
        )

    def apply(
        self, action: "up.plans.ActionInstance"
    ) -> Dict["up.model.FNode", "up.model.FNode"]:
        action_id = self._action_key_to_id.get(self._action_key(action))
        if action_id is None:
            raise UPUsageError(
                f"SDRSimulator: unrecognized action instance {action} -- not "
                "part of the grounded problem this simulator was built from."
            )

        if not native_api.sim_apply_action(action_id):
            raise UPUsageError("The given action is not applicable!")

        observation: Dict["up.model.FNode", "up.model.FNode"] = {}
        if isinstance(action.action, SensingAction) and action.action.observed_fluents:
            subs = dict(zip(action.action.parameters, action.actual_parameters))
            for observed in action.action.observed_fluents:
                grounded = self._substituter.substitute(observed, subs)
                fact_id = self._converter.fluent_to_id.get(str(grounded))
                if fact_id is None:
                    continue
                value = native_api.sim_get_fact_value(fact_id)
                observation[grounded] = self._em.TRUE() if value == 1 else self._em.FALSE()
        return observation

    def is_goal_reached(self) -> bool:
        return native_api.sim_is_goal_reached()

    def destroy(self) -> None:
        native_api.sim_session_destroy()
