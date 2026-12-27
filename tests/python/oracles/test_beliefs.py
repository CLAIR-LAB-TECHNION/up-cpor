# SPDX-License-Identifier: GPL-3.0-or-later
"""The two exact beliefs, on cases made by hand and compared with each other on random ones."""

from itertools import combinations

import pytest
import z3

from oracles import testing
from oracles.bmc_belief import BmcBelief
from up_cpor import _core
from up_cpor._core import Belief, Formula, Literal, LiteralSet, Problem, Run, State, World

TRUE = [_core.conjunction_token(0)]


def explicit_belief(problem: Problem, run: Run | None = None) -> Belief:
    return testing.ExplicitBelief(problem, 1024, run or Run())


def bmc_belief(problem: Problem, run: Run | None = None) -> Belief:
    return BmcBelief.before_any_action(problem, run or Run())


@pytest.fixture(params=[explicit_belief, bmc_belief])
def belief_of(request):
    return request.param


def positive(count: int) -> list[Literal]:
    return [Literal(fact, True) for fact in range(count)]


def conjunction(*literals: Literal) -> list[int]:
    return [literal.code for literal in literals] + [_core.conjunction_token(len(literals))]


def literals_of(known: LiteralSet, facts: int) -> set[Literal]:
    return {literal for p in positive(facts) for literal in (p, ~p) if literal in known}


def initially_true(world: World | None) -> set[int] | None:
    return world and {fact for fact in range(len(world.initial)) if world.initial[fact]}


def test_constraints_on_the_initial_state(belief_of):
    on_b2_b3, on_b3_b2, table_b2, table_b3, clear_b2, clear_b3, same = positive(7)
    problem = Problem(["on b2 b3", "on b3 b2", "table b2", "table b3", "clear b2", "clear b3", "same b1 b1"])
    for oneof in [
        [table_b3, on_b3_b2],
        [table_b2, on_b2_b3],
        [clear_b3, on_b2_b3],
        [clear_b2, on_b3_b2],
        [clear_b3, clear_b2],
        [table_b3, table_b2],
    ]:
        problem.add_oneof(oneof)
    problem.add_constraint([(~on_b3_b2).code, (~on_b2_b3).code, _core.disjunction_token(2)])
    problem.set_known(same)
    belief = belief_of(problem)

    assert literals_of(belief.known(), 7) == {same}
    assert not belief.entails(Formula(table_b3))
    assert belief.entails(Formula(table_b3), [~on_b3_b2])
    assert belief.entails(Formula(~table_b3), [on_b3_b2])
    assert belief.entails(Formula(~on_b3_b2), [on_b2_b3])
    assert not belief.observe(on_b2_b3).observe(on_b3_b2).consistent()
    observed = belief.observe(on_b2_b3)
    expected = {on_b2_b3, ~on_b3_b2, ~table_b2, table_b3, clear_b2, ~clear_b3, same}
    assert literals_of(observed.known(), 7) == expected


def rooms() -> tuple[Problem, list[Literal]]:
    """The agent is in one of three rooms. "check" writes into two facts whether it is in the third one."""
    checked, room1, room2, room3, free_a, free_b = literals = positive(6)
    problem = Problem(["checked", "room 1", "room 2", "room 3", "free a", "free b"])
    problem.set_known(~checked)
    problem.add_oneof([room1, room2, room3])
    effects = [(TRUE, checked)]
    for room, a, b in [(room1, free_a, ~free_b), (room2, free_a, ~free_b), (room3, ~free_a, free_b)]:
        effects += [(conjunction(~checked, room), a), (conjunction(~checked, room), b)]
    problem.add_action("check", TRUE, effects)
    problem.add_sensing_action("look", TRUE, free_a.fact)
    return problem, literals


def test_an_observation_settles_its_own_branch_only(belief_of):
    problem, (checked, room1, room2, room3, free_a, free_b) = rooms()
    before = belief_of(problem).apply(0).apply(1)
    is_free, is_taken = before.observe(free_a), before.observe(~free_a)
    assert literals_of(is_free.known(), 6) == {checked, ~room3, free_a, ~free_b}
    assert literals_of(is_taken.known(), 6) == {checked, ~room1, ~room2, room3, ~free_a, free_b}
    assert literals_of(before.known(), 6) == {checked}


def test_worlds_are_enumerated_by_excluding_the_ones_already_found(belief_of):
    problem, (_, room1, room2, room3, free_a, _) = rooms()
    belief = belief_of(problem).apply(0).observe(free_a)
    found: list[World] = []
    for _ in range(8):
        world = belief.world([], [world.initial for world in found])
        assert world.current == problem.progress(0, world.initial)
        found.append(world)
    assert belief.world([], [world.initial for world in found]) is None
    assert [initially_true(world) for world in found] == [
        {room2.fact},
        {room2.fact, 5},
        {room2.fact, 4},
        {room2.fact, 4, 5},
        {room1.fact},
        {room1.fact, 5},
        {room1.fact, 4},
        {room1.fact, 4, 5},
    ]
    assert len({tuple(world.current) for world in found}) == 2
    assert initially_true(belief.world([room1])) == {room1.fact}
    assert initially_true(belief.world([room3])) == {room2.fact}


def test_adding_wins_over_deleting(belief_of):
    p, condition = positive(2)
    problem = Problem(["p", "condition"])
    problem.set_known(condition)
    problem.add_action("a", TRUE, [(TRUE, ~p), ([condition.code], p)])
    belief = belief_of(problem).apply(0)
    assert belief.consistent()
    assert belief.entails(Formula(p))
    assert not belief.entails(~problem.goal)


def test_an_observation_settles_a_value_that_was_overwritten(belief_of):
    p, copy = positive(2)
    problem = Problem(["p", "copy"])
    problem.add_action("move", TRUE, [([p.code], copy), ([(~p).code], ~copy), (TRUE, ~p)])
    moved = belief_of(problem).apply(0)
    assert initially_true(moved.world([p])) == {0}
    assert initially_true(moved.world([~p])) == set()

    belief = moved.observe(copy)
    assert literals_of(belief.known(), 2) == {~p, copy}
    assert belief.world([~p]) == World(State([True, False]), State([False, True]))
    assert initially_true(belief.world([copy])) == {0, 1}


def test_preferences_are_satisfied_in_their_order(belief_of):
    a, b, c = positive(3)
    problem = Problem(["a", "b", "c"])
    problem.add_oneof([a, b, c])
    belief = belief_of(problem)
    only = {literal: State([literal == fact for fact in (a, b, c)]) for literal in (a, b, c)}
    assert initially_true(belief.world([])) == {2}
    assert initially_true(belief.world([b, a])) == {1}
    assert initially_true(belief.world([~c, ~b, b])) == {0}
    assert initially_true(belief.world([], [only[c]])) == {1}
    assert initially_true(belief.world([c, a], [only[c]])) == {0}
    assert belief.world([a], list(only.values())) is None


def test_a_witness_is_the_first_world_in_which_the_formula_fails_now(belief_of):
    problem, (checked, _, room2, room3, free_a, _) = rooms()
    belief = belief_of(problem).apply(0)
    assert initially_true(belief.witness(Formula(free_a))) == {room3.fact}
    assert initially_true(belief.witness(Formula(~free_a))) == {room2.fact}
    assert belief.witness(Formula(checked)) is None


def test_a_contradictory_assumption_entails_everything_and_changes_nothing(belief_of):
    problem, (checked, room1, room2, _, _, _) = rooms()
    belief = belief_of(problem)
    assert belief.entails(Formula(checked), [room1, room2])
    assert belief.entails(Formula(checked), [checked])
    assert belief.entails(~problem.goal, [room1, ~room1])
    assert belief.consistent()
    assert literals_of(belief.known(), 6) == {~checked}


def test_a_contradictory_observation_leaves_no_world(belief_of):
    problem, (checked, *_) = rooms()
    contradictory = belief_of(problem).observe(checked)
    for belief in (contradictory, contradictory.apply(0)):
        assert not belief.consistent()
        assert belief.entails(~problem.goal)
        assert len(literals_of(belief.known(), 6)) == 12
        assert belief.world([]) is None
        assert belief.witness(~problem.goal) is None


def test_an_action_needs_a_known_precondition(belief_of):
    problem = Problem(["p"])
    problem.add_action("a", conjunction(Literal(0, True)), [])
    belief = belief_of(problem)
    with pytest.raises(RuntimeError, match="the precondition of a "):
        belief.apply(0)
    belief.observe(Literal(0, True)).apply(0)


def test_queries_keep_the_deadline(belief_of):
    run = Run()
    belief = belief_of(Problem(["p"]), run)
    run.deadline.start(0.0)
    for query in (belief.witness, belief.entails):
        with pytest.raises(_core.Interrupted):
            query(Formula(Literal(0, True)))
    with pytest.raises(_core.Interrupted):
        belief.world([])


def test_the_deadline_stops_the_solver():
    holes = 9
    problem = Problem([f"pigeon {i} is in hole {j}" for i in range(holes + 1) for j in range(holes)])
    pigeons = [[Literal(i * holes + j, True) for j in range(holes)] for i in range(holes + 1)]
    for pigeon in pigeons:
        problem.add_oneof(pigeon)
    for one, other in combinations(pigeons, 2):
        for p, q in zip(one, other, strict=True):
            problem.add_constraint([(~p).code, (~q).code, _core.disjunction_token(2)])
    run = Run()
    belief = bmc_belief(problem, run)
    run.deadline.start(0.05)
    with pytest.raises(_core.Interrupted):
        belief.consistent()  # takes many seconds without a deadline


def test_a_solver_without_an_answer_proves_nothing(monkeypatch):
    run = Run()
    belief = bmc_belief(Problem(["p"]), run)
    monkeypatch.setattr(z3.Solver, "check", lambda _: z3.unknown)
    with pytest.raises(RuntimeError, match="no answer"):
        belief.consistent()

    def run_out_of_time(_):
        run.deadline.start(0.0)
        return z3.unknown

    monkeypatch.setattr(z3.Solver, "check", run_out_of_time)
    with pytest.raises(_core.Interrupted):
        belief.consistent()


def test_only_the_formula_over_the_history_handles_many_worlds():
    problem = Problem([f"p{i}" for i in range(60)])
    problem.add_action("a", TRUE, [([Literal(i, True).code], Literal(i + 1, i % 2 == 0)) for i in range(59)])
    with pytest.raises(_core.UnsupportedProblem):
        explicit_belief(problem)
    belief = bmc_belief(problem).apply(0).observe(Literal(1, False))
    assert initially_true(belief.world([Literal(0, True), Literal(7, True)])) == {7}


@pytest.mark.parametrize("seed", range(60))
def test_the_two_beliefs_agree_on_random_histories(seed):
    rng = testing.Rng(seed)
    options = testing.RandomProblemOptions()
    options.hidden = 3 + rng.below(3)
    options.formula_depth = rng.below(3)
    problem = testing.random_problem(options, rng)
    formulas = [testing.random_formula(problem, options.formula_depth, rng) for _ in range(6)]
    formulas += [problem.goal, *(action.precondition for action in problem.actions)]

    def random_literals(most: int) -> list[Literal]:
        return [Literal(rng.below(options.facts), rng.coin()) for _ in range(rng.below(most + 1))]

    explicit, bmc = explicit_belief(problem), bmc_belief(problem)
    for _ in range(8):
        assert bmc.consistent() == explicit.consistent()
        assert literals_of(bmc.known(), options.facts) == literals_of(explicit.known(), options.facts)
        for formula in formulas:
            assumptions = random_literals(3)
            assert bmc.entails(formula) == explicit.entails(formula)
            assert bmc.entails(formula, assumptions) == explicit.entails(formula, assumptions)
            assert bmc.witness(formula) == explicit.witness(formula)
        excluded: list[State] = []
        for _ in range(3):
            preferences = random_literals(4)
            world = explicit.world(preferences, excluded)
            assert bmc.world(preferences, excluded) == world
            if world:
                excluded.append(world.initial)

        applicable = [i for i, action in enumerate(problem.actions) if explicit.entails(action.precondition)]
        if applicable and rng.below(3) > 0:
            action = applicable[rng.below(len(applicable))]
            explicit, bmc = explicit.apply(action), bmc.apply(action)
        else:
            observed = Literal(rng.below(options.facts), rng.coin())
            if explicit.entails(Formula(~observed)) and rng.below(4) > 0:
                observed = ~observed  # mostly something possible
            explicit, bmc = explicit.observe(observed), bmc.observe(observed)
