// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/explicit_belief.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "model/transition.hpp"
#include "oracles/random_problems.hpp"
#include "util/errors.hpp"

using namespace cpor;

namespace {

/// The initial states by definition, in the order of ExplicitBelief::worlds().
std::vector<World> worlds_by_definition(const Problem& problem) {
  std::vector<World> worlds;
  for (unsigned bits = 0; bits < (1u << problem.facts()); ++bits) {
    State state(problem.facts());
    for (int fact = 0; fact < problem.facts(); ++fact) {
      state.assign({fact, ((bits >> (problem.facts() - 1 - fact)) & 1) != 0});
    }
    bool possible = true;
    for (int fact = 0; fact < problem.facts(); ++fact) {
      possible = possible && !problem.initial.known.contains({fact, !state[fact]});
    }
    for (Formula f : problem.initial.constraints) possible = possible && holds(problem.formulas, f, state);
    for (const std::vector<Literal>& oneof : problem.initial.oneofs) {
      int holding = 0;
      for (Literal l : oneof) holding += state.satisfies(l) ? 1 : 0;
      possible = possible && holding == 1;
    }
    if (possible) worlds.push_back({state, state});
  }
  return worlds;
}

std::shared_ptr<Problem> problem_with_facts(int count) {
  std::vector<std::string> names(count);
  for (int fact = 0; fact < count; ++fact) names[fact] = "p" + std::to_string(fact);
  return std::make_shared<Problem>(std::move(names));
}

}  // namespace

TEST_CASE("the initial worlds are the states that satisfy every constraint, in order") {
  Rng rng(1);
  RandomProblemOptions options;
  options.hidden = 5;
  for (int round = 0; round < 300; ++round) {
    options.oneofs = static_cast<int>(rng.below(3));
    options.disjunctions = static_cast<int>(rng.below(4));
    const auto problem = random_problem(options, rng);
    for (std::uint64_t i = rng.below(3); i > 0; --i) {  // may contradict the other constraints
      problem->initial.constraints.push_back(random_formula(problem->formulas, 2, rng));
    }
    REQUIRE(ExplicitBelief(problem, 32, std::make_shared<Run>()).worlds() == worlds_by_definition(*problem));
  }
}

TEST_CASE("more worlds than the limit are refused, never truncated") {
  const auto problem = problem_with_facts(3);
  const auto run = std::make_shared<Run>();
  CHECK(ExplicitBelief(problem, 8, run).worlds().size() == 8);
  CHECK_THROWS_AS(ExplicitBelief(problem, 7, run), UnsupportedProblem);
}

TEST_CASE("few worlds among many hidden facts are found quickly") {
  constexpr int kDerived = 100, kOneof = 32, kFree = 3;
  const auto problem = problem_with_facts(kDerived + kOneof + kFree);
  FormulaPool& formulas = problem->formulas;
  std::vector<Formula> definitions;
  Rng rng(1);
  const auto random_literal = [&] {
    const int fact = kDerived + static_cast<int>(rng.below(kOneof + kFree));
    return Literal(fact, rng.coin());
  };
  for (int fact = 0; fact < kDerived; ++fact) {  // is the conjunction of two facts that come later
    const Literal p(fact, true), q = random_literal(), r = random_literal();
    definitions.push_back(formulas.disjunction({~p, formulas.conjunction({q, r})}));
    definitions.push_back(formulas.disjunction({p, ~q, ~r}));
  }
  std::vector<Literal>& oneof = problem->initial.oneofs.emplace_back();
  for (int i = 0; i < kOneof; ++i) oneof.emplace_back(kDerived + i, true);
  const auto run = std::make_shared<Run>();
  run->deadline.start(30.0);
  problem->initial.constraints = definitions;
  CHECK(ExplicitBelief(problem, 256, run).worlds().size() == 32 * 8);
  problem->initial.constraints = {formulas.conjunction(definitions)};
  CHECK(ExplicitBelief(problem, 256, run).worlds().size() == 32 * 8);
}

TEST_CASE("the deadline ends the enumeration") {
  const auto run = std::make_shared<Run>();
  run->deadline.start(0.0);
  CHECK_THROWS_AS(ExplicitBelief(problem_with_facts(3), 8, run), Interrupted);
}
