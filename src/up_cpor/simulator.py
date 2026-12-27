# SPDX-License-Identifier: GPL-3.0-or-later
"""A simulated environment for an agent that does not know its initial state."""

from collections.abc import Mapping

from unified_planning.exceptions import UPUnsupportedProblemTypeError, UPUsageError
from unified_planning.model import FNode, Problem
from unified_planning.model.contingent import ExecutionEnvironment
from unified_planning.plans import ActionInstance

from up_cpor import _core
from up_cpor.engine import Parameters
from up_cpor.grounding import ground, observation


class SDRSimulator(ExecutionEnvironment):
    """Executes actions from one of the possible initial states of a problem, which the agent is not told."""

    def __init__(self, problem: Problem, random_seed: int = 0, world: Mapping[FNode, bool] | None = None):
        """
        :param problem: The problem to simulate.
        :param random_seed: Selects the initial state among all that satisfy the constraints of the problem.
        :param world: Initial values that are not left to the seed, by ground fluent expression. Only fluents that
            occur in the constraints can be given; the others have the values that the problem gives them.

        Raises UPUsageError if an argument is wrong or if no initial state is possible, and
        UPUnsupportedProblemTypeError for a problem that cannot be simulated.
        """
        super().__init__(problem)  # type: ignore[arg-type]
        try:
            self._ground = ground(problem.clone(), keep_known_observations=True)
        except _core.UnsupportedProblem as error:
            raise UPUnsupportedProblemTypeError(str(error)) from error
        core = self._ground.core
        run = _core.Run(Parameters(random_seed=random_seed).random_seed)
        belief: _core.Belief = _core.RegressionBelief(core, run)
        for fluent, value in (world or {}).items():
            fact = self._ground.facts.get(fluent)
            if fact is None or not core.is_hidden(fact):
                raise UPUsageError(f"the problem does not leave the initial value of {fluent} open")
            if not isinstance(value, bool):
                raise UPUsageError(f"the value of {fluent} must be a Python bool, not {value!r}")
            belief = belief.observe(_core.Literal(fact, value))
        possible = _core.RandomSampler(core).sample(belief, 1, run)
        if not possible:
            raise UPUsageError("the problem has no initial state" + (" with the given values" if world else ""))
        self._state = possible[0].initial

    @property
    def state(self) -> dict[FNode, bool]:
        """The present value of every fluent expression that was unknown initially or that an action can change or
        observes."""
        return {fluent: self._state[fact] for fluent, fact in self._ground.facts.items()}

    def apply(self, action: ActionInstance) -> dict[FNode, FNode]:
        """Executes an action and returns what it observes: the value of one fluent, or nothing.

        Raises UPUsageError if the problem has no such action or it is not applicable, and changes nothing then.
        """
        core = self._ground.core
        number = self._ground.number_of(action)
        if number is None or not core.holds(core.action(number).precondition, self._state):
            raise UPUsageError(f"{action} is not an applicable action of the problem")
        state = core.progress(number, self._state)
        observed = core.action(number).observed
        report = observation(self._ground.actions[number], None if observed is None else state[observed])
        self._state = state  # the last step, so that Ctrl-C before it changes nothing
        return report

    def is_goal_reached(self) -> bool:
        return bool(self._ground.core.holds(self._ground.core.goal, self._state))
