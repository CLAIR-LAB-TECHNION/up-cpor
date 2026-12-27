# SPDX-License-Identifier: GPL-3.0-or-later
"""The way that docs/DECISIONS.md describes to split an action that acts and senses."""

from collections import OrderedDict
from typing import Any

import pytest
from unified_planning.environment import Environment
from unified_planning.io import PDDLReader
from unified_planning.model import InstantaneousAction
from unified_planning.model.contingent import SensingAction

from harness.validator import validate
from up_cpor.engine import CPORImpl

# Every cell is lit or not, and the light shows it for the cell that the agent is in. A step reports the light and then
# changes it. It also reports whether the cell that it leaves is hot. No cell can be entered twice.
DOMAIN = """(define (domain corridor) (:requirements :adl :contingent) (:types cell) (:constants end - cell)
    (:predicates (at ?c - cell) (next ?c ?d - cell) (lit ?c - cell) (light) (hot ?c - cell) (told ?c - cell)
                 (felt ?c - cell))
    (:action step :parameters (?c ?d - cell) :precondition (and (at ?c) (next ?c ?d))
     :effect (and (not (at ?c)) (at ?d) (when (lit ?d) (light)) (when (not (lit ?d)) (not (light))))
     :observe (and (light) (hot ?c)))
    (:action tell-lit :parameters (?c - cell) :precondition (and (at end) (lit ?c)) :effect (told ?c))
    (:action tell-dark :parameters (?c - cell) :precondition (and (at end) (not (lit ?c))) :effect (told ?c))
    (:action tell-hot :parameters (?c - cell) :precondition (and (at end) (hot ?c)) :effect (felt ?c))
    (:action tell-cold :parameters (?c - cell) :precondition (and (at end) (not (hot ?c))) :effect (felt ?c)))"""
PROBLEM = """(define (problem three-cells) (:domain corridor) (:objects c1 c2 c3 - cell)
    (:init (at c1) (next c1 c2) (next c2 c3) (next c3 end) (unknown (lit c1)) (unknown (lit c2)) (unknown (lit c3))
           (oneof (light) (not (lit c1))) (unknown (hot c1)) (unknown (hot c2)) (unknown (hot c3)))
    (:goal (and (told c1) (told c2) (told c3) (felt c1) (felt c2) (felt c3))))"""


def split(problem: Any, name: str) -> None:
    """Replaces the sensing action `name`, whatever it observes and changes, without losing an observation."""
    old, others = problem.action(name), [action for action in problem.actions if action.name != name]
    not_ = problem.environment.expression_manager.Not
    parameters = OrderedDict((p.name, p.type) for p in old.parameters)
    act = InstantaneousAction(name, parameters, problem.environment)
    for precondition in old.preconditions:
        act.add_precondition(precondition)
    for effect in old.effects:
        act.add_effect(effect.fluent, effect.value, effect.condition, effect.forall)
    problem.clear_actions()
    problem.add_actions([*others, act])
    for number, observed in enumerate(old.observed_fluents):
        saw = problem.add_fluent(f"saw_{name}_{number}", default_initial_value=False)
        act.add_precondition(not_(saw))
        act.add_effect(saw, True, observed)
        read = SensingAction(f"read_{name}_{number}", _env=problem.environment)
        read.add_observed_fluent(saw())
        forget = InstantaneousAction(f"forget_{name}_{number}", _env=problem.environment)
        forget.add_precondition(saw)
        forget.add_effect(saw, False)
        problem.add_actions([read, forget])


@pytest.mark.parametrize("seed", range(5))
def test_no_observation_is_lost(seed):
    problem: Any = PDDLReader(Environment()).parse_problem_string(DOMAIN, PROBLEM)
    split(problem, "step")
    result: Any = CPORImpl(random_seed=seed).solve(problem)
    assert result.plan is not None, result.log_messages
    assert validate(problem, result.plan).result == "valid"
