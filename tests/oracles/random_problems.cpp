// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/random_problems.hpp"

#include <algorithm>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "model/state.hpp"

namespace cpor {

namespace {

std::vector<int> all_facts(int count) {
  std::vector<int> facts(count);
  std::iota(facts.begin(), facts.end(), 0);
  return facts;
}

/// Between one and `most` different elements of `facts`, which is not empty.
std::vector<int> some_of(std::vector<int> facts, std::size_t most, Rng& rng) {
  rng.shuffle(facts);
  facts.resize(1 + rng.below(std::min(most, facts.size())));
  return facts;
}

Literal random_literal(int facts, Rng& rng) {
  const int fact = static_cast<int>(rng.below(facts));
  return {fact, rng.coin()};
}

/// Makes the facts known that are not hidden, and adds constraints that hold in one initial state chosen before.
void add_initial_condition(Problem& problem, const RandomProblemOptions& options, Rng& rng) {
  State initial(problem.facts());
  for (int fact = 0; fact < problem.facts(); ++fact) initial.assign({fact, rng.coin()});

  std::vector<int> hidden = all_facts(problem.facts());
  rng.shuffle(hidden);
  for (; static_cast<int>(hidden.size()) > options.hidden; hidden.pop_back()) {
    problem.initial.known.insert({hidden.back(), initial[hidden.back()]});
  }
  if (hidden.empty()) return;

  for (int i = 0; i < options.oneofs; ++i) {
    std::vector<Literal> literals;
    for (int fact : some_of(hidden, 4, rng))
      literals.emplace_back(fact, literals.empty() ? initial[fact] : !initial[fact]);
    problem.initial.oneofs.push_back(std::move(literals));
  }
  for (int i = 0; i < options.disjunctions; ++i) {
    std::vector<Formula> literals;
    for (int fact : some_of(hidden, 3, rng)) {
      literals.emplace_back(Literal(fact, literals.empty() ? initial[fact] : rng.coin()));
    }
    problem.initial.constraints.push_back(problem.formulas.disjunction(std::move(literals)));
  }
}

std::vector<Effect> random_effects(Problem& problem, const RandomProblemOptions& options, Rng& rng) {
  std::vector<Effect> effects;
  const std::uint64_t count = rng.below(options.effects + 1);
  for (std::uint64_t i = 0; i < count; ++i) {
    const Literal literal = random_literal(problem.facts(), rng);
    const auto conflicts = [&](const Effect& other) { return other.literal == ~literal; };
    if (!options.conflicting_effects && std::any_of(effects.begin(), effects.end(), conflicts)) continue;
    const bool conditional = options.conditional_effects && rng.coin();
    effects.push_back(
        {conditional ? random_formula(problem.formulas, options.formula_depth, rng) : Formula(true), literal});
  }
  return effects;
}

}  // namespace

Formula random_formula(FormulaPool& pool, int depth, Rng& rng) {
  std::vector<Formula> parts;
  for (int fact : some_of(all_facts(pool.facts()), 3, rng)) {
    if (depth == 0 || rng.coin()) {
      parts.emplace_back(Literal(fact, rng.coin()));
    } else {
      parts.push_back(~random_formula(pool, depth - 1, rng));
    }
  }
  return pool.conjunction(std::move(parts));
}

std::shared_ptr<Problem> random_problem(const RandomProblemOptions& options, Rng& rng) {
  std::vector<std::string> names(options.facts);
  for (int fact = 0; fact < options.facts; ++fact) names[fact] = "p" + std::to_string(fact);
  auto problem = std::make_shared<Problem>(std::move(names));
  add_initial_condition(*problem, options, rng);

  const auto precondition = [&] {
    return rng.coin() ? Formula(true) : random_formula(problem->formulas, options.formula_depth, rng);
  };
  for (int i = 0; i < options.actions; ++i) {
    const Formula required = precondition();
    problem->add_action("a" + std::to_string(i), required, random_effects(*problem, options, rng));
  }
  for (int i = 0; i < options.sensing_actions; ++i) {
    const Formula required = precondition();
    problem->add_sensing_action("s" + std::to_string(i), required, static_cast<int>(rng.below(options.facts)));
  }
  problem->goal = random_formula(problem->formulas, options.formula_depth, rng);
  return problem;
}

}  // namespace cpor
