// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/transition.hpp"

#include <doctest/doctest.h>

#include "model/problem.hpp"
#include "model/state.hpp"
#include "oracles/random_problems.hpp"
#include "util/rng.hpp"

using namespace cpor;

namespace {

constexpr int kFacts = 4;
const Literal p(0, true), q(1, true), c(2, true), d(3, true);

Problem problem() { return Problem({"p", "q", "c", "d"}); }

State state_of(unsigned bits) {
  State state(kFacts);
  for (int f = 0; f < kFacts; ++f) state.assign({f, ((bits >> f) & 1) != 0});
  return state;
}

/// The definition of an action's effect: an effect whose condition holds fires, and adding wins.
State apply_by_definition(const Problem& problem, const std::vector<Effect>& effects, const State& before) {
  State after = before;
  for (bool value : {false, true}) {
    for (const Effect& effect : effects) {
      if (effect.literal.value() == value && holds(problem.formulas, effect.condition, before)) {
        after.assign(effect.literal);
      }
    }
  }
  return after;
}

}  // namespace

TEST_CASE("a formula in a state") {
  Problem pr = problem();
  const Formula both = pr.formulas.conjunction({p, q}), either = pr.formulas.disjunction({p, q});
  const auto values = [&](unsigned bits) {
    std::vector<bool> result;
    for (Formula f : {Formula(p), both, either, Formula(~p)}) result.push_back(holds(pr.formulas, f, state_of(bits)));
    return result;
  };
  CHECK(values(0b00) == std::vector<bool>{false, false, false, true});
  CHECK(values(0b01) == std::vector<bool>{true, false, true, false});
  CHECK(values(0b11) == std::vector<bool>{true, true, true, false});
}

TEST_CASE("an action collects its effects by fact") {
  Problem pr = problem();
  pr.add_action("a", Formula(true), {{d, q}, {c, p}, {d, p}, {Formula(true), ~q}});
  const Action& a = pr.actions[0];
  REQUIRE(a.writes.size() == 2);
  CHECK(a.writes[0].fact == 0);
  CHECK(a.writes[0].add == pr.formulas.disjunction({c, d}));
  CHECK(a.writes[0].del == Formula(false));
  CHECK(a.writes[1].add == Formula(d));
  CHECK(a.writes[1].del == Formula(true));
  CHECK_FALSE(a.observed);
}

TEST_CASE("conditions read the state before the action") {
  Problem pr = problem();
  pr.add_action("swap", Formula(true), {{p, q}, {~p, ~q}, {q, p}, {~q, ~p}});
  CHECK(progress(pr.formulas, pr.actions[0], state_of(0b0001)) == state_of(0b0010));
  CHECK(progress(pr.formulas, pr.actions[0], state_of(0b0010)) == state_of(0b0001));
}

TEST_CASE("adding wins over deleting") {
  Problem pr = problem();
  pr.add_action("a", Formula(true), {{c, p}, {d, ~p}});
  const Action& a = pr.actions[0];
  CHECK(progress(pr.formulas, a, state_of(0b1100))[0]);  // both conditions hold
  CHECK(progress(pr.formulas, a, state_of(0b1101))[0]);
  CHECK_FALSE(progress(pr.formulas, a, state_of(0b1001))[0]);  // only the deleting one
  CHECK(progress(pr.formulas, a, state_of(0b0001))[0]);        // neither: unchanged
}

TEST_CASE("known literals through an action") {
  Problem pr = problem();
  pr.add_action("a", Formula(true), {{c, p}, {Formula(true), ~p}, {d, q}});
  const auto after = [&](std::initializer_list<Literal> literals) {
    LiteralSet known(kFacts);
    for (Literal l : literals) known.insert(l);
    return progress(pr.formulas, pr.actions[0], known);
  };
  CHECK(after({~c}).contains(~p));
  CHECK(after({c}).contains(p));
  CHECK_FALSE(after({p}).contains(p));   // deleted unless c holds
  CHECK_FALSE(after({p}).contains(~p));  // added if c holds
  CHECK(after({q}).contains(q));         // can only be set true
  CHECK_FALSE(after({~q}).contains(~q));
  CHECK(after({~q, ~d}).contains(~q));
  CHECK(after({d, ~c}).contains(d));  // not written

  pr.add_action("b", Formula(true), {{c, ~p}});
  LiteralSet known(kFacts);
  for (Literal l : {p, ~c}) known.insert(l);
  CHECK(progress(pr.formulas, pr.actions[1], known) == known);  // nothing is deleted
}

TEST_CASE("regression through single effects") {
  Problem pr = problem();
  const Formula p_and_c = pr.formulas.conjunction({p, c});
  pr.add_action("a", Formula(true), {{Formula(true), q}, {p_and_c, ~p}});
  const auto before = [&](Formula f) {
    FormulaPool::Memo memo;
    return regress(pr.formulas, pr.actions[0], f, memo);
  };
  CHECK(before(q) == Formula(true));
  CHECK(before(p) == pr.formulas.conjunction({p, ~c}));
  CHECK(before(~d) == Formula(~d));
}

TEST_CASE("random actions: progression, regression and known literals agree with the definition") {
  Rng rng(1);
  for (int round = 0; round < 300; ++round) {
    Problem pr = problem();
    std::vector<Effect> effects;
    for (std::uint64_t i = 0, n = 1 + rng.below(5); i < n; ++i) {
      effects.push_back(
          {random_formula(pr.formulas, 2, rng), Literal(static_cast<int>(rng.below(kFacts)), rng.coin())});
    }
    pr.add_action("a", Formula(true), effects);
    const Action& a = pr.actions[0];
    const Formula f = random_formula(pr.formulas, 3, rng);
    FormulaPool::Memo memo;
    const Formula before = regress(pr.formulas, a, f, memo);
    const Formula not_before = regress(pr.formulas, a, ~f, memo);
    LiteralSet known(kFacts);
    for (int fact = 0; fact < kFacts; ++fact) {
      if (rng.coin()) known.insert({fact, rng.coin()});
    }
    const LiteralSet known_after = progress(pr.formulas, a, known);
    for (unsigned bits = 0; bits < (1u << kFacts); ++bits) {
      const State state = state_of(bits);
      const State next = progress(pr.formulas, a, state);
      REQUIRE(next == apply_by_definition(pr, effects, state));
      REQUIRE(holds(pr.formulas, before, state) == holds(pr.formulas, f, next));
      REQUIRE(holds(pr.formulas, not_before, state) != holds(pr.formulas, f, next));
      bool possible = true;
      for (int fact = 0; fact < kFacts; ++fact) possible = possible && !known.contains({fact, !state[fact]});
      for (int fact = 0; possible && fact < kFacts; ++fact) REQUIRE_FALSE(known_after.contains({fact, !next[fact]}));
    }
  }
}

TEST_CASE("a fact is hidden unless its initial value is known") {
  Problem pr = problem();
  pr.initial.known.insert(p);
  pr.initial.known.insert(~q);
  pr.initial.oneofs = {{p, c}};
  CHECK_FALSE(pr.is_hidden(0));
  CHECK_FALSE(pr.is_hidden(1));
  CHECK(pr.is_hidden(2));
}
