// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/initial_belief.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "core/allocations.hpp"
#include "core/small_stack.hpp"
#include "model/transition.hpp"
#include "oracles/explicit_belief.hpp"
#include "oracles/random_problems.hpp"
#include "util/rng.hpp"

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

/// Adds constraints about the facts from `first` on: if the literals hold, one more pigeon than there are holes needs a
/// place, which takes a solver long to refute.
void add_pigeons_if(const std::vector<Formula>& literals, int first, int holes, Problem& problem) {
  FormulaPool& pool = problem.formulas;
  const auto in = [&](int pigeon, int hole) { return Literal(first + pigeon * holes + hole, true); };
  for (int pigeon = 0; pigeon <= holes; ++pigeon) {
    std::vector<Formula> anywhere;
    for (Formula l : literals) anywhere.push_back(~l);
    for (int hole = 0; hole < holes; ++hole) {
      anywhere.emplace_back(in(pigeon, hole));
      for (int other = 0; other < pigeon; ++other) {
        problem.initial.constraints.push_back(pool.disjunction({~in(pigeon, hole), ~in(other, hole)}));
      }
    }
    problem.initial.constraints.push_back(pool.disjunction(anywhere));
  }
}

}  // namespace

TEST_CASE("unit propagation finds what the constraints and the observations imply about the initial state") {
  Problem pr = problem();
  const auto root = std::make_shared<InitialBelief>(pr, std::make_shared<Run>());
  CHECK(root->known() == set_of({~e}));
  const LiteralSet all = set_of({~e, ~a, b, ~c, ~d});
  CHECK(InitialBelief(root, pr.formulas, Formula(~a)).known() == all);
  pr.initial.constraints.push_back(pr.formulas.disjunction({~a, e}));
  CHECK(InitialBelief(pr, std::make_shared<Run>()).known() == all);
}

TEST_CASE("branches do not see each other's additions") {
  Problem pr = problem();
  const auto root = std::make_shared<InitialBelief>(pr, std::make_shared<Run>());
  CHECK_FALSE(root->possible(pr.formulas, pr.formulas.conjunction({b, c})));  // loads a solver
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

TEST_CASE("the answer to a question does not depend on the questions before it") {
  Rng rng(5);
  int possible = 0, impossible = 0;
  for (int round = 0; round < 50; ++round) {
    RandomProblemOptions options;
    options.facts = 6;
    options.hidden = 5;
    options.disjunctions = 6;
    const auto pr = random_problem(options, rng);
    const ExplicitBelief exact(pr, 1000, std::make_shared<Run>());
    const InitialBelief belief(*pr, std::make_shared<Run>());
    for (int question = 0; question < 100; ++question) {  // enough to replace the solver several times
      const Formula f = random_formula(pr->formulas, 2, rng);
      const std::vector<World>& worlds = exact.worlds();
      const bool expected = std::any_of(worlds.begin(), worlds.end(),
                                        [&](const World& world) { return holds(pr->formulas, f, world.initial); });
      REQUIRE(belief.possible(pr->formulas, f) == expected);
      ++(expected ? possible : impossible);
    }
  }
  CHECK(possible > 500);
  CHECK(impossible > 500);
}

TEST_CASE("three states that were found answer questions without a search") {
  Problem pr({"a", "b", "c", "d", "e"});
  FormulaPool& pool = pr.formulas;
  pr.initial.constraints.push_back(~c);
  const auto run = std::make_shared<Run>();
  const auto belief = std::make_shared<InitialBelief>(pr, run);
  const auto searches = [&](const InitialBelief& asked, const std::vector<Formula>& questions, bool possible = true) {
    const std::int64_t before = run->metrics.counts["sat"];
    for (Formula f : questions) CHECK(asked.possible(pool, f) == possible);
    return run->metrics.counts["sat"] - before;
  };
  const auto only = [&](std::initializer_list<Literal> true_facts) {
    std::vector<Formula> all;
    for (Literal l : {a, b, c, d, e}) {
      all.emplace_back(std::find(true_facts.begin(), true_facts.end(), l) != true_facts.end() ? l : ~l);
    }
    return pool.conjunction(all);
  };
  const Formula neither_a_nor_b = pool.conjunction({~a, ~b});

  CHECK(searches(*belief, {b}) == 1);  // tries false first
  CHECK(searches(*belief, {only({b}), ~a}) == 0);
  CHECK(searches(*belief, {pool.conjunction({~b, ~d})}) == 1);  // tries the opposite of the example
  CHECK(searches(*belief, {only({a, e}), only({b}), a, ~a, e, ~e}) == 0);
  CHECK(searches(*belief, {pool.conjunction({a, b})}) == 1);  // tries the values of the last example
  CHECK(searches(*belief, {only({a, b, e}), only({a, e}), only({b})}) == 0);
  CHECK(searches(*belief, {c}, false) == 1);

  // A belief that is made from another one keeps the examples that are possible in it.
  const InitialBelief none(belief, pool, Formula(d)), one(belief, pool, Formula(~e)), two(belief, pool, Formula(e)),
      all(belief, pool, pool.disjunction({b, e}));
  CHECK(searches(none, {b}) == 1);
  CHECK(searches(none, {only({b, d})}) == 0);
  CHECK(searches(one, {only({b})}) == 0);
  CHECK(searches(one, {a}) == 1);
  CHECK(searches(one, {only({a, d}), only({b})}) == 0);
  CHECK(searches(two, {only({a, e}), only({a, b, e})}) == 0);
  CHECK(searches(two, {d}) == 1);
  CHECK(searches(two, {only({a, b, d, e}), only({a, e}), only({a, b, e})}) == 0);
  CHECK(searches(all, {only({b}), only({a, e}), only({a, b, e})}) == 0);
  CHECK(searches(all, {pool.conjunction({b, d})}) == 1);
  CHECK(searches(all, {only({b, d}), only({a, e}), only({a, b, e})}) == 0);

  // The examples are replaced in turn.
  CHECK(searches(*belief, {neither_a_nor_b}) == 1);  // false first again
  CHECK(searches(*belief, {only({}), only({a, e}), only({a, b, e})}) == 0);
  CHECK(searches(*belief, {pool.conjunction({~a, b})}) == 1);  // the opposite of the last one again
  CHECK(searches(*belief, {only({b, d}), only({}), only({a, b, e})}) == 0);
  CHECK(searches(*belief, {pool.conjunction({d, e})}) == 1);  // the values of the last one again
  CHECK(searches(*belief, {only({a, b, d, e}), only({b, d}), only({})}) == 0);
  CHECK(searches(*belief, {only({a, b, e})}) == 1);
}

TEST_CASE("many questions about different facts need few searches") {
  const int facts = 50, questions = 300;
  const Literal last(facts - 1, true);
  const auto searches = [&](const auto& add_constraints, const auto& question) {
    Problem pr(std::vector<std::string>(facts, "fact"));
    add_constraints(pr);
    const auto run = std::make_shared<Run>();
    const InitialBelief belief(pr, run);
    for (int i = 0; i < questions; ++i) CHECK(belief.possible(pr.formulas, question(pr.formulas, i)));
    return run->metrics.counts["sat"];
  };
  // One of two facts holds, and one of them if a fact of a question does not. Trying false first can make that one true
  // for every question again, and then only the fact of this question.
  for (const auto& [x, y] : {std::pair(b, last), std::pair(last, b)}) {
    const auto one_holds = [&, x = x, y = y](Problem& pr) {
      pr.initial.constraints = {pr.formulas.disjunction({x, y})};
      for (int fact = 4; fact < facts - 1; ++fact) {
        pr.initial.constraints.push_back(pr.formulas.disjunction({x, Literal(fact, true)}));
      }
    };
    CHECK(searches(one_holds, [&](FormulaPool& pool, int i) {
            return pool.conjunction({a, Literal(4 + i % (facts - 5), true)});
          }) <= 3);
    CHECK(searches(one_holds, [&, x = x](FormulaPool& pool, int i) {
            return i == 0 ? Formula(x) : pool.disjunction({~x, i % 2 == 0 ? c : ~c});
          }) <= 3);
  }
  // The questions agree on the value of every fact, but each of them is about four facts only. The first one asks for
  // a state that answers none of the others.
  const auto no_constraints = [](Problem&) {};
  const auto expect = [&](std::int64_t limit, const auto& value_of) {
    Rng rng(1);
    CHECK(searches(no_constraints, [&](FormulaPool& pool, int question) {
            if (question == 0) return Formula(~a);
            std::vector<Formula> parts{a};
            for (int i = 0; i < 3; ++i) {
              const int fact = 1 + static_cast<int>(rng.below(facts - 1));
              parts.emplace_back(Literal(fact, value_of(fact)));
            }
            return pool.conjunction(parts);
          }) <= limit);
  };
  expect(4, [](int) { return false; });
  expect(100, [](int) { return true; });
  expect(100, [](int fact) { return fact % 3 == 0; });
}

TEST_CASE("a hard part of a belief is avoided where false first avoids it") {
  // The examples can prefer a and b, but a new solver tries false first for them, before it decides about the pigeons.
  constexpr int kHoles = 8, kOthers = 2 + (kHoles + 1) * kHoles, kFacts = kOthers + 31;
  Problem pr(std::vector<std::string>(kFacts, "fact"));
  FormulaPool& pool = pr.formulas;
  add_pigeons_if({a, b}, 2, kHoles, pr);
  int polls = 0;
  const auto run = std::make_shared<Run>(0, Trace(), Deadline([&] { ++polls; }, std::chrono::milliseconds(0)));
  const InitialBelief belief(pr, run);
  CHECK(belief.possible(pool, Formula(true)));
  for (int fact = kOthers + 1; fact < kFacts; ++fact) {
    const Literal either = fact % 2 == 0 ? a : b;
    CHECK(belief.possible(pool, pool.conjunction({Literal(fact, true), Literal(fact - 1, false), either})));
  }
  CHECK(run->metrics.counts["sat"] > 20);
  CHECK(polls < 20000);
  CHECK_FALSE(belief.possible(pool, pool.conjunction({a, b})));
  CHECK(polls > 20000);
}

TEST_CASE("a hard question gets a new solver with all that is known, and the old one stays") {
  // The pigeons come if a, b and c hold. The facts from e on are a group with auxiliary variables, and e is false.
  constexpr int kHoles = 5, kPigeons = 11;
  Problem pr(std::vector<std::string>(kPigeons + (kHoles + 1) * kHoles, "fact"));
  FormulaPool& pool = pr.formulas;
  add_pigeons_if({a, b, c}, kPigeons, kHoles, pr);
  std::vector<Literal> group;
  for (int fact = e.fact(); fact < kPigeons; ++fact) group.emplace_back(fact, true);
  pr.initial.oneofs.push_back(group);
  pr.initial.known.insert(group.back());
  const auto run = std::make_shared<Run>();
  const auto belief = std::make_shared<InitialBelief>(pr, run);
  const auto loads = [&](const InitialBelief& asked, Formula f, bool possible) {
    const std::int64_t before = run->metrics.counts["sat_load"];
    CHECK(asked.possible(pool, f) == possible);
    return run->metrics.counts["sat_load"] - before;
  };
  CHECK(loads(*belief, Formula(true), true) == 1);
  const Formula hard = pool.conjunction({a, pool.disjunction({pool.conjunction({c, d}), e})});
  CHECK(loads(*belief, hard, true) == 1);
  const std::int64_t searches = run->metrics.counts["sat"];
  CHECK(belief->possible(pool, hard));  // the state that was found answers it
  CHECK(run->metrics.counts["sat"] == searches);
  CHECK(loads(*belief, Formula(~group.back()), false) == 0);
  CHECK(loads(*belief, pool.conjunction({b, ~c, d}), true) == 0);
  const InitialBelief child(belief, pool, Formula(c));
  CHECK(loads(child, pool.conjunction({a, b}), false) == 2);
  CHECK(belief->possible(pool, pool.conjunction({a, b})));
}

TEST_CASE("the solver is kept while the questions stay small and nothing new is made from the belief") {
  Problem pr(std::vector<std::string>(50, "fact"));
  pr.initial.constraints.push_back(pr.formulas.disjunction({~a, ~b}));
  const auto run = std::make_shared<Run>();
  const auto root = std::make_shared<InitialBelief>(pr, run);
  const Formula never = pr.formulas.conjunction({a, b});  // no example answers this, so every question needs a search
  const auto loads = [&](int questions, const InitialBelief& belief, Formula question) {
    const std::int64_t before = run->metrics.counts["sat_load"];
    for (int i = 0; i < questions; ++i) CHECK_FALSE(belief.possible(pr.formulas, question));
    return run->metrics.counts["sat_load"] - before;
  };
  CHECK(loads(2, *root, never) == 1);
  const std::int64_t many = loads(300, *root, never);
  CHECK(many > 5);  // it is replaced when it has grown
  CHECK(many < 100);
  std::vector<Formula> all;
  for (int fact = 0; fact < pr.facts(); ++fact) all.emplace_back(Literal(fact, true));
  const Formula wide = pr.formulas.conjunction({a, b, pr.formulas.disjunction(all)});  // one clause, but a long one
  const InitialBelief other(pr, run);
  CHECK(loads(3, other, wide) == 3);
  const auto next = std::make_shared<InitialBelief>(root, pr.formulas, Formula(c));
  CHECK(loads(2, *next, never) == 1);
  CHECK(loads(3, *root, never) == 3);

  pr.initial.constraints.push_back(never);
  const InitialBelief no_state(pr, run);
  CHECK(loads(300, no_state, Formula(true)) > 3);  // it has no clauses, but the solver has a variable for it
}

TEST_CASE("a small question adds little to the solver of a belief with many facts") {
  Problem pr(std::vector<std::string>(1000, "fact"));
  const Formula never = pr.formulas.conjunction({a, b});
  pr.initial.constraints.push_back(~never);
  const InitialBelief belief(pr, std::make_shared<Run>());
  const std::size_t before = reallocated_bytes;
  for (int i = 0; i < 100; ++i) CHECK_FALSE(belief.possible(pr.formulas, never));
  CHECK(reallocated_bytes - before < 10 * 1000 * 1000);
}

TEST_CASE("a question that ran out of memory leaves nothing behind for the next one") {
  Problem pr = problem();
  FormulaPool& pool = pr.formulas;
  const Formula b_and_c = pool.conjunction({b, c}), not_a_but_c = pool.conjunction({~a, c});
  const Formula wide =
      pool.conjunction({pool.disjunction({a, c}), pool.disjunction({b, d}), pool.disjunction({~a, d})});
  int failures = 0;
  for (bool failed = true; failed;) {  // the first allocation fails, then the second, and so on
    const InitialBelief belief(pr, std::make_shared<Run>());
    CHECK_FALSE(belief.possible(pool, b_and_c));  // loads a solver
    allocations_left = failures + 1;
    try {
      belief.possible(pool, wide);
      failed = false;
    } catch (const std::bad_alloc&) {
      ++failures;
    }
    allocations_left = 0;
    CHECK(belief.possible(pool, Formula(~a)));
    CHECK_FALSE(belief.possible(pool, b_and_c));
    CHECK(belief.possible(pool, wide));
    CHECK_FALSE(belief.possible(pool, not_a_but_c));
  }
  CHECK(failures > 10);
}

TEST_CASE("the preferred state of a formula") {
  const Problem pr = problem();
  const auto run = std::make_shared<Run>();
  const InitialBelief belief(pr, run);
  const auto state = [&](Formula f, const std::vector<Literal>& preferences, const std::vector<State>& excluding) {
    return belief.preferred_state(pr.formulas, f, preferences, excluding);
  };
  CHECK(state(Formula(true), {}, {}) == state_of({b}));
  CHECK(state(Formula(true), {}, {state_of({b})}) == state_of({a, d}));
  CHECK(state(Formula(true), {}, {state_of({b, e})}) == state_of({b}));  // e is false in every state
  CHECK(state(Formula(c), {}, {}) == state_of({a, c}));
  CHECK(state(Formula(true), {d, b}, {}) == state_of({a, d}));
  CHECK_FALSE(state(Formula(~b), {}, {state_of({a, c}), state_of({a, d})}).has_value());
  CHECK(run->metrics.counts.at("sat") == 6);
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
  Problem constraint = problem(), known = problem(), oneof = problem();
  constraint.initial.constraints.push_back(constraint.formulas.conjunction({b, c}));
  known.initial.known.insert(e);  // it is known to be false as well
  oneof.initial.oneofs.emplace_back();
  for (const Problem& pr : {constraint, known, oneof}) {
    const InitialBelief belief(pr, std::make_shared<Run>());
    CHECK_FALSE(belief.possible(pr.formulas, Formula(true)));
    CHECK_FALSE(belief.preferred_state(pr.formulas, Formula(true), {}, {}).has_value());
  }
}
