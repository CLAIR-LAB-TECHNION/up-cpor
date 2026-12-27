// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/cnf.hpp"

#include <doctest/doctest.h>

#include "logic/sat_solver.hpp"
#include "model/transition.hpp"
#include "oracles/random_problems.hpp"

using namespace cpor;

namespace {

State state_of(int facts, unsigned bits) {
  State state(facts);
  for (int p = 0; p < facts; ++p) state.assign({p, ((bits >> p) & 1) != 0});
  return state;
}

struct Solver : SatSolver {
  Solver(int facts, const Cnf& cnf, Deadline& deadline) : SatSolver(facts, deadline) {
    add_auxiliary(cnf.variables - facts);
    for (const std::vector<Literal>& clause : cnf.clauses) add_clause(clause);
  }
};

/// Whether the clauses have a model that extends `state`.
bool allows(const Cnf& cnf, const State& state) {
  Deadline deadline;
  Solver solver(state.facts(), cnf, deadline);
  for (int p = 0; p < state.facts(); ++p) solver.add_clause({Literal(p, state[p])});
  return solver.solve();
}

}  // namespace

TEST_CASE("the clauses of a formula allow exactly the states that satisfy it") {
  constexpr int kFacts = 4;
  Rng rng(1);
  for (int round = 0; round < 500; ++round) {
    FormulaPool pool(kFacts);
    const Formula f = random_formula(pool, 4, rng);
    const Formula g = round % 2 == 0 ? f : ~f;
    Cnf cnf{kFacts, {}};
    cnf.require(pool, g);
    for (unsigned bits = 0; bits < (1u << kFacts); ++bits) {
      const State state = state_of(kFacts, bits);
      REQUIRE(allows(cnf, state) == holds(pool, g, state));
    }
  }
}

TEST_CASE("constants as clauses") {
  const FormulaPool pool(1);
  Cnf cnf{1, {}};
  cnf.require(pool, Formula(true));
  CHECK(cnf.clauses.empty());
  cnf.require(pool, Formula(false));
  CHECK_FALSE(allows(cnf, State(1)));
}

TEST_CASE("clauses are linear in a formula that would explode if it was distributed") {
  constexpr int kFacts = 40;
  FormulaPool pool(kFacts);
  std::vector<Formula> pairs;
  for (int p = 0; p < kFacts; p += 2) pairs.push_back(pool.conjunction({Literal(p, true), Literal(p + 1, true)}));
  Cnf cnf{kFacts, {}};
  cnf.require(pool, pool.disjunction(pairs));
  CHECK(cnf.variables == kFacts + kFacts / 2);
  CHECK(cnf.clauses.size() == 1 + kFacts);
}

TEST_CASE("a conjunction that is a part of many others is required once") {
  constexpr int kFacts = 40, kDepth = 50;
  FormulaPool pool(kFacts);
  std::vector<Formula> literals[2];
  for (int p = 0; p < kFacts; ++p) literals[p % 2].emplace_back(Literal(p, true));
  Formula left(true), right(true);
  for (int i = 0; i < kDepth; ++i) {
    const Formula both = pool.conjunction({left, right});
    left = pool.as_one_part(pool.conjunction({both, pool.conjunction(literals[0])}));
    right = pool.as_one_part(pool.conjunction({both, pool.conjunction(literals[1])}));
  }
  Cnf cnf{kFacts, {}};
  cnf.require(pool, pool.conjunction({left, right}));
  CHECK(cnf.clauses.size() == kFacts);
}

TEST_CASE("exactly one of the literals holds") {
  for (int count = 0; count <= 9; ++count) {
    std::vector<Literal> literals;
    literals.reserve(count);
    for (int p = 0; p < count; ++p) literals.emplace_back(p, p % 3 != 0);
    Cnf cnf{count, {}};
    cnf.require_exactly_one(literals);
    CHECK(static_cast<int>(cnf.clauses.size()) <= 1 + 3 * count);
    for (unsigned bits = 0; bits < (1u << count); ++bits) {
      const State state = state_of(count, bits);
      int holding = 0;
      for (Literal l : literals) holding += state.satisfies(l) ? 1 : 0;
      REQUIRE(allows(cnf, state) == (holding == 1));
    }
  }
}

TEST_CASE("a repeated literal of an exactly-one counts every time") {
  for (int count : {3, 8}) {  // one for each encoding
    std::vector<Literal> literals(count, Literal(0, true));
    literals.back() = Literal(1, true);
    Cnf cnf{2, {}};
    cnf.require_exactly_one(literals);
    CHECK(allows(cnf, state_of(2, 0b10)));
    CHECK_FALSE(allows(cnf, state_of(2, 0b01)));
  }
}

TEST_CASE("opposite literals of an exactly-one exclude the others") {
  for (int facts : {2, 8}) {  // one for each encoding
    std::vector<Literal> literals;
    for (int p = facts - 1; p >= 0; --p) literals.emplace_back(p, true);
    literals.emplace_back(0, false);
    Cnf cnf{facts, {}};
    cnf.require_exactly_one(literals);
    CHECK(allows(cnf, state_of(facts, 0b00)));
    CHECK(allows(cnf, state_of(facts, 0b01)));
    CHECK_FALSE(allows(cnf, state_of(facts, 0b10)));
    CHECK_FALSE(allows(cnf, state_of(facts, 0b11)));
  }
}

TEST_CASE("unit propagation is enough to use a large exactly-one") {
  constexpr int kCount = 20;
  std::vector<Literal> literals;
  literals.reserve(kCount);
  for (int p = 0; p < kCount; ++p) literals.emplace_back(p, true);
  Cnf cnf{kCount, {}};
  cnf.require_exactly_one(literals);
  Deadline deadline;
  Solver one_true(kCount, cnf, deadline);
  one_true.add_clause({literals[7]});
  Solver one_left(kCount, cnf, deadline);
  for (int p = 0; p < kCount; ++p) {
    if (p != 7) one_left.add_clause({~literals[p]});
  }
  for (int p = 0; p < kCount; ++p) {
    CHECK(one_true.fixed(p) == (p == 7));
    CHECK(one_left.fixed(p) == (p == 7));
  }
}
