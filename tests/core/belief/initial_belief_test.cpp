// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/initial_belief.hpp"

#include <doctest/doctest.h>

#include <utility>

#include "core/small_stack.hpp"

using namespace cpor;

namespace {

const Literal a(0, true), b(1, true), c(2, true), d(3, true), e(4, true);

/// a or b; exactly one of b, c, d; e is false.
Problem problem() {
  Problem problem({"a", "b", "c", "d", "e"});
  problem.initial.constraints.push_back(problem.formulas.disjunction({a, b}));
  problem.initial.oneofs.push_back({b, c, d});
  problem.initial.known.insert(~e);
  return problem;
}

LiteralSet set_of(std::initializer_list<Literal> literals) {
  LiteralSet set(5);
  for (Literal l : literals) set.insert(l);
  return set;
}

State state_of(std::initializer_list<Literal> true_facts) {
  State state(5);
  for (Literal l : true_facts) state.assign(l);
  return state;
}

}  // namespace

TEST_CASE("unit propagation finds what an observation implies about the initial state") {
  const Problem pr = problem();
  const auto root = std::make_shared<InitialBelief>(pr, std::make_shared<Run>());
  CHECK(root->known() == set_of({~e}));
  const auto one_left = std::make_shared<InitialBelief>(root, pr.formulas, Formula(~a));
  CHECK(one_left->known() == set_of({~e, ~a, b, ~c, ~d}));
}

TEST_CASE("branches do not see each other's additions") {
  Problem pr = problem();
  const auto root = std::make_shared<InitialBelief>(pr, std::make_shared<Run>());
  // Both additions use auxiliary variables, which have the same numbers.
  const auto left = std::make_shared<InitialBelief>(
      root, pr.formulas, pr.formulas.disjunction({pr.formulas.conjunction({a, b}), pr.formulas.conjunction({~a, b})}));
  const auto right = std::make_shared<InitialBelief>(
      root, pr.formulas, pr.formulas.disjunction({pr.formulas.conjunction({a, c}), pr.formulas.conjunction({~a, d})}));
  CHECK_FALSE(left->possible(pr.formulas, Formula(~b)));
  CHECK(left->possible(pr.formulas, Formula(~a)));
  CHECK_FALSE(right->possible(pr.formulas, Formula(b)));
  CHECK_FALSE(right->possible(pr.formulas, Formula(~a)));  // d needs b, which excludes d
  CHECK(root->possible(pr.formulas, pr.formulas.conjunction({~a, b})));
}

TEST_CASE("the preferred state of a formula") {
  const Problem pr = problem();
  const InitialBelief belief(pr, std::make_shared<Run>());
  const auto state = [&](Formula f, const std::vector<Literal>& preferences, const std::vector<State>& excluding) {
    return belief.preferred_state(pr.formulas, f, preferences, excluding);
  };
  CHECK(state(Formula(true), {}, {}) == state_of({b}));
  CHECK(state(Formula(true), {}, {state_of({b})}) == state_of({a, d}));
  CHECK(state(Formula(c), {}, {}) == state_of({a, c}));
  CHECK(state(Formula(true), {d, b}, {}) == state_of({a, d}));
  CHECK_FALSE(state(Formula(~b), {}, {state_of({a, c}), state_of({a, d})}).has_value());
}

TEST_CASE("exactly-one constraints that overlap") {
  const Literal p(0, true), q(1, true), r(2, true);
  const auto state = [&](std::vector<std::vector<Literal>> oneofs, Formula f) {
    Problem pr({"p", "q", "r"});
    pr.initial.oneofs = std::move(oneofs);
    const InitialBelief belief(pr, std::make_shared<Run>());
    const std::optional<State> found = belief.preferred_state(pr.formulas, f, {}, {});
    CHECK(belief.possible(pr.formulas, f) == found.has_value());
    return found;
  };
  State q_and_r(3);
  q_and_r.assign(q);
  q_and_r.assign(r);
  CHECK(state({{p, q}, {p, r}}, Formula(true)) == q_and_r);
  CHECK_FALSE(state({{p, q}, {q, r}, {r, p}}, Formula(true)).has_value());
  CHECK_FALSE(state({{p, q}, {~p, q}}, Formula(p)).has_value());

  Problem pr({"p", "q", "r"});
  pr.initial.oneofs = {{p, q}, {p, r}};
  const Formula one_of_q_r =
      pr.formulas.conjunction({pr.formulas.disjunction({q, r}), pr.formulas.disjunction({~q, ~r})});
  const Formula p_or_q = pr.formulas.disjunction({p, q});
  const InitialBelief belief(pr, std::make_shared<Run>());
  CHECK_FALSE(belief.possible(pr.formulas, one_of_q_r));
  CHECK(belief.possible(pr.formulas, p_or_q));
}

TEST_CASE("a long chain of additions needs no recursion") {
  const Problem pr = problem();
  auto belief = std::make_shared<InitialBelief>(pr, std::make_shared<Run>());
  for (int i = 0; i < 3000; ++i) belief = std::make_shared<InitialBelief>(belief, pr.formulas, Formula(true));
  on_small_stack(64, [&] { belief.reset(); });
}

TEST_CASE("contradictory conditions leave no state") {
  Problem constraint = problem(), known = problem();
  constraint.initial.constraints.push_back(constraint.formulas.conjunction({b, c}));
  known.initial.known.insert(e);  // it is known to be false as well
  for (const Problem& pr : {constraint, known}) {
    const InitialBelief belief(pr, std::make_shared<Run>());
    CHECK_FALSE(belief.possible(pr.formulas, Formula(true)));
    CHECK_FALSE(belief.preferred_state(pr.formulas, Formula(true), {}, {}).has_value());
  }
}
