# SPDX-License-Identifier: GPL-3.0-or-later
"""A belief as one formula over the whole history, for problems with too many worlds to enumerate."""

from collections.abc import Iterable, Sequence
from functools import cached_property

import z3

from up_cpor._core import Belief, Formula, Literal, LiteralSet, Problem, Run, State, World

Values = list[z3.BoolRef]  # of the facts at one time


class BmcBelief(Belief):
    """The history as in bounded model checking, answered by Z3.

    There is a variable for the initial value of every hidden fact and one for every step of the history and fact that
    the step writes. So a model of the history is a possible world together with everything that happened to it.
    """

    def __init__(
        self, problem: Problem, run: Run, initial: Values, current: Values, history: list[z3.BoolRef], steps: int
    ) -> None:
        super().__init__()
        self._problem = problem
        self._run = run
        self._initial = initial
        self._current = current
        self._history = history
        self._steps = steps

    @classmethod
    def before_any_action(cls, problem: Problem, run: Run) -> "BmcBelief":
        initial = [
            z3.Bool(f"{fact}@0") if problem.is_hidden(fact) else z3.BoolVal(Literal(fact, True) in problem.known)
            for fact in range(len(problem.fact_names))
        ]
        constraints = [_holds(problem, constraint, initial) for constraint in problem.constraints]
        oneofs = [z3.PbEq([(_value(literal, initial), 1) for literal in oneof], 1) for oneof in problem.oneofs]
        return cls(problem, run, initial, initial, constraints + oneofs, 0)

    def consistent(self) -> bool:
        return self._model([]) is not None

    def entails(self, formula: Formula, assuming: Sequence[Literal] = ()) -> bool:
        return self._model([self._fails(formula), *(_value(literal, self._current) for literal in assuming)]) is None

    def known(self) -> LiteralSet:
        """All literals that hold in every possible state."""
        facts = range(len(self._current))
        model = self._model([])
        if model is None:
            return LiteralSet(len(facts), [Literal(fact, value) for fact in facts for value in (True, False)])
        known = []
        candidates = [Literal(fact, _is_true(self._current[fact], model)) for fact in facts]
        while candidates:
            literal = candidates.pop()
            model = self._model([_value(~literal, self._current)])
            if model is None:
                known.append(literal)
            else:
                candidates = [other for other in candidates if _is_true(_value(other, self._current), model)]
        return LiteralSet(len(facts), known)

    def apply(self, action: int) -> "BmcBelief":
        """Raises RuntimeError if the precondition is not entailed."""
        applied = self._problem.actions[action]
        if not self.entails(applied.precondition):
            raise RuntimeError(f"the precondition of {applied.name} does not hold in every possible state")
        current = list(self._current)
        equations = []
        for write in applied.writes:
            before = self._current[write.fact]
            after = z3.Bool(f"{write.fact}@{self._steps + 1}")
            added = _holds(self._problem, write.add_condition, self._current)
            deleted = _holds(self._problem, write.delete_condition, self._current)
            equations.append(after == z3.Or(added, z3.And(before, z3.Not(deleted))))
            current[write.fact] = after
        return self._next(current, equations)

    def observe(self, literal: Literal) -> "BmcBelief":
        return self._next(self._current, [_value(literal, self._current)])

    def world(self, preferences: Sequence[Literal], excluding: Sequence[State] = ()) -> World | None:
        different = [z3.Or([value != state[fact] for fact, value in enumerate(self._initial)]) for state in excluding]
        return self._first_world(preferences, different)

    def witness(self, formula: Formula) -> World | None:
        return self._first_world([], [self._fails(formula)])

    def _next(self, current: Values, events: list[z3.BoolRef]) -> "BmcBelief":
        """The belief after a step that led to the values `current` and in which `events` held."""
        return BmcBelief(self._problem, self._run, self._initial, current, self._history + events, self._steps + 1)

    def _fails(self, formula: Formula) -> z3.BoolRef:
        return z3.Not(_holds(self._problem, formula, self._current))

    def _first_world(self, preferences: Iterable[Literal], conditions: list[z3.BoolRef]) -> World | None:
        """The world that Belief.world() determines among those that satisfy `conditions`."""
        model = self._model(conditions)
        if model is None:
            return None
        decided = list(conditions)
        for literal in [*preferences, *(Literal(fact, False) for fact in range(len(self._initial)))]:
            wish = _value(literal, self._initial)
            better = model if _is_true(wish, model) else self._model([*decided, wish])
            if better is not None:
                model = better
                decided.append(wish)
        initial, current = ([_is_true(value, model) for value in values] for values in (self._initial, self._current))
        return World(State(initial), State(current))

    def _model(self, conditions: list[z3.BoolRef]) -> z3.ModelRef | None:
        """A model of the history and the conditions, or None if there is none."""
        deadline = self._run.deadline
        deadline.check()
        self._solver.set("timeout", 1 + int(min(1000 * deadline.remaining(), 2**32 - 2)))
        self._solver.push()
        self._solver.add(conditions)
        answer = self._solver.check()
        model = self._solver.model() if answer == z3.sat else None
        self._solver.pop()
        if answer == z3.unknown:
            deadline.check()
            raise RuntimeError(f"Z3 has no answer: {self._solver.reason_unknown()}")
        return model

    @cached_property
    def _solver(self) -> z3.Solver:
        solver = z3.Solver()
        solver.add(self._history)
        return solver


def _value(literal: Literal, values: Values) -> z3.BoolRef:
    return values[literal.fact] if literal.value else z3.Not(values[literal.fact])


def _holds(problem: Problem, formula: Formula, values: Values) -> z3.BoolRef:
    stack: Values = []
    named = [*values]  # and what each token completes
    for token in problem.postfix(formula):
        if token >= 0:
            stack.append(_value(Literal(token // 2, token % 2 == 0), named))
        else:
            operands, is_disjunction = divmod(-2 - token, 2)
            first = len(stack) - operands
            stack[first:] = [z3.Or(stack[first:]) if is_disjunction else z3.And(stack[first:])]
        named.append(stack[-1])
    return stack[0]


def _is_true(value: z3.BoolRef, model: z3.ModelRef) -> bool:
    return z3.is_true(model.eval(value, model_completion=True))
