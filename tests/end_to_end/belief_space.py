# SPDX-License-Identifier: GPL-3.0-or-later
"""The beliefs of a tiny problem according to unified-planning. Nothing here comes from the package that is tested."""

from collections import defaultdict
from collections.abc import Iterator
from itertools import product
from typing import Any

from unified_planning.engines import UPSequentialSimulator
from unified_planning.model import FNode, UPState
from unified_planning.model.contingent import ContingentProblem, ExecutionEnvironment, SensingAction
from unified_planning.model.walkers import StateEvaluator
from unified_planning.plans import ActionInstance

Belief = frozenset[UPState]


class BeliefSpace:
    """The states and beliefs that applicable actions and possible observations lead to."""

    def __init__(self, problem: ContingentProblem, max_beliefs: int):
        """
        :param problem: It must declare every hidden fluent as unknown, whatever else it says about it.
        :param max_beliefs: How many beliefs are visited. If there are more, the space is not complete.
        """
        self.problem = problem
        self._simulator = UPSequentialSimulator(problem, error_on_failed_checks=False)
        self._instances = [
            action(*objects)
            for action in problem.actions
            for objects in product(*(problem.objects(parameter.type) for parameter in action.parameters))
        ]
        self.initial: Belief = frozenset(self._initial_states())
        self.outcomes: dict[UPState, dict[str, tuple[UPState, dict[FNode, FNode]]]] = {}
        """For every state and the name of every applicable action, the next state and what is observed."""
        self._successors: dict[Belief, list[set[Belief]]] = {}
        """For every belief and every applicable action, the beliefs that can be the next one."""
        beliefs = [self.initial] if self.initial else []
        for belief in beliefs:  # `beliefs` grows while it is visited
            if belief not in self._successors and len(self._successors) < max_beliefs:
                self._successors[belief] = [*self._explore(belief)]
                beliefs.extend(set().union(*self._successors[belief]))
        self.is_complete = self._successors.keys() == set(beliefs)

    def is_goal(self, state: UPState) -> bool:
        return self._simulator.is_goal(state)

    def has_dead_ends(self) -> bool:
        return self._solvable(self._successors) != self._successors.keys()

    def needs_observations(self) -> bool:
        """Whether there are initial states, but no sequence of actions that leads from all of them to the goal."""
        without = {
            belief: [after for after in actions if len(after) == 1] for belief, actions in self._successors.items()
        }
        return bool(self.initial) and self.initial not in self._solvable(without)

    def _solvable(self, successors: dict[Belief, list[set[Belief]]]) -> set[Belief]:
        """The beliefs from which a plan leads to the goal."""
        solvable = {belief for belief in successors if all(map(self.is_goal, belief))}
        while more := {
            belief for belief in successors.keys() - solvable if any(after <= solvable for after in successors[belief])
        }:
            solvable |= more
        return solvable

    def _initial_states(self) -> Iterator[UPState]:
        evaluator, manager = StateEvaluator(self.problem), self.problem.environment.expression_manager
        hidden = [literal for literal in self.problem.hidden_fluents if literal.is_fluent_exp()]
        for values in product([manager.FALSE(), manager.TRUE()], repeat=len(hidden)):
            initial: Any = self._simulator.get_initial_state()
            state = initial.make_child(dict(zip(hidden, values, strict=True)))
            ors, oneofs = (
                [sum(evaluator.evaluate(member, state).is_true() for member in members) for members in constraints]
                for constraints in (self.problem.or_constraints, self.problem.oneof_constraints)
            )
            if all(number >= 1 for number in ors) and all(number == 1 for number in oneofs):
                yield state

    def _explore(self, belief: Belief) -> Iterator[set[Belief]]:
        for state in belief - self.outcomes.keys():
            self.outcomes[state] = {
                str(instance): self._outcome(state, instance)
                for instance in self._instances
                if self._simulator.is_applicable(state, instance)
            }
        for name in set.intersection(*(set(self.outcomes[state]) for state in belief)):
            after = defaultdict(set)
            for state in belief:
                next_state, observation = self.outcomes[state][name]
                after[frozenset(observation.items())].add(next_state)
            yield set(map(frozenset, after.values()))

    def _outcome(self, state: Any, instance: ActionInstance) -> Any:
        action = instance.action
        if not isinstance(action, SensingAction):
            return self._simulator.apply_unsafe(state, instance), {}
        [literal] = action.observed_fluents
        parameters: Any = dict(zip(action.parameters, instance.actual_parameters, strict=True))
        fluent = (literal.arg(0) if literal.is_not() else literal).substitute(parameters)
        return state, {fluent: state.get_value(fluent)}


class Execution(ExecutionEnvironment):
    """Executes actions from one of the initial states."""

    def __init__(self, space: BeliefSpace, state: UPState):
        super().__init__(space.problem)
        self._space = space
        self._state = state

    def apply(self, action: ActionInstance) -> dict[FNode, FNode]:
        self._state, observation = self._space.outcomes[self._state][str(action)]
        return observation

    def is_goal_reached(self) -> bool:
        return self._space.is_goal(self._state)
