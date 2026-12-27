# SPDX-License-Identifier: GPL-3.0-or-later
"""The regression belief from Python, on problems with too many worlds to enumerate."""

import pytest

from oracles import testing
from oracles.bmc_belief import BmcBelief
from up_cpor._core import Formula, Literal, RegressionBelief, Run


@pytest.mark.parametrize("seed", range(8))
def test_answers_agree_with_the_formula_over_the_history(seed):
    rng = testing.Rng(seed)
    options = testing.RandomProblemOptions()
    options.facts, options.hidden, options.oneofs, options.disjunctions = 40, 30, 5, 15
    options.actions, options.effects = 10, 12
    problem = testing.random_problem(options, rng)
    formulas = [testing.random_formula(problem, 2, rng) for _ in range(6)]

    def literal() -> Literal:
        return Literal(rng.below(options.facts), rng.coin())

    run = Run()
    oracle = BmcBelief.before_any_action(problem, Run())
    belief = testing.CheckedBelief(problem, RegressionBelief(problem, run), oracle)
    for _ in range(12):
        world = belief.world([literal() for _ in range(10)])
        belief.world([literal()], [world.initial])
        for formula in [Formula(literal()), formulas[rng.below(6)]]:
            belief.entails(formula, [literal(), literal()])
            belief.entails(formula)
            belief.witness(formula)
        belief.known()
        action = rng.below(len(problem.actions))
        if belief.entails(problem.actions[action].precondition):
            belief = belief.apply(action)
        fact = rng.below(options.facts)
        belief = belief.observe(Literal(fact, belief.world([literal()]).current[fact]))
    seen = literal()
    contradiction = belief.observe(~seen).observe(seen)
    assert not contradiction.consistent()
    assert contradiction.entails(Formula(literal()))
    assert run.counts["belief"] > run.counts["sat"] > 0
