// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/random_problems.hpp"

#include <algorithm>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "model/state.hpp"
#include "model/transition.hpp"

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

Formula random_formula(FormulaPool& pool, const std::vector<int>& facts, int depth, Rng& rng) {
  std::vector<Formula> parts;
  for (int fact : some_of(facts, 3, rng)) {
    if (depth == 0 || rng.coin()) {
      parts.emplace_back(Literal(fact, rng.coin()));
    } else {
      parts.push_back(~random_formula(pool, facts, depth - 1, rng));
    }
  }
  return pool.conjunction(parts);
}

/// Makes those of `facts` known that are not hidden, and adds constraints that hold in one initial state chosen before.
void add_initial_condition(Problem& problem, const std::vector<int>& facts, const RandomProblemOptions& options,
                           Rng& rng) {
  State initial(problem.facts());
  for (int fact : facts) initial.assign({fact, rng.coin()});

  std::vector<int> hidden = facts;
  rng.shuffle(hidden);
  for (; static_cast<int>(hidden.size()) > options.hidden; hidden.pop_back()) {
    problem.initial.known.insert({hidden.back(), initial[hidden.back()]});
  }
  if (hidden.empty()) return;

  for (int i = 0; i < options.oneofs; ++i) {
    std::vector<Literal> literals;
    for (int fact : i == 0 && options.long_oneof ? hidden : some_of(hidden, 4, rng)) {
      literals.emplace_back(fact, literals.empty() ? initial[fact] : !initial[fact]);
    }
    if (rng.below(4) == 0) literals.push_back(literals.size() > 1 && rng.coin() ? literals.back() : ~literals.front());
    rng.shuffle(literals);
    problem.initial.oneofs.push_back(std::move(literals));
  }
  for (int i = 0; i < options.disjunctions; ++i) {
    if (options.formula_depth > 0 && rng.coin()) {
      const Formula f = random_formula(problem.formulas, hidden, options.formula_depth, rng);
      problem.initial.constraints.push_back(holds(problem.formulas, f, initial) ? f : ~f);
      continue;
    }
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
  return random_formula(pool, all_facts(pool.facts()), depth, rng);
}

std::shared_ptr<Problem> random_problem(const RandomProblemOptions& options, Rng& rng) {
  std::vector<std::string> names(options.facts);
  for (int fact = 0; fact < options.facts; ++fact) names[fact] = "p" + std::to_string(fact);
  auto problem = std::make_shared<Problem>(std::move(names));
  add_initial_condition(*problem, all_facts(options.facts), options, rng);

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

std::shared_ptr<Problem> random_corridor(int stages, int hidden, Rng& rng, bool any_conditions) {
  std::vector<std::string> names;
  for (int fact = 0; fact < hidden; ++fact) names.push_back("hidden" + std::to_string(fact));
  for (int stage = 0; stage <= stages; ++stage) names.push_back("at" + std::to_string(stage));
  const Literal flag(static_cast<int>(names.size()), true);
  if (any_conditions) names.emplace_back("flag");
  const auto at = [&](int stage) { return Literal(hidden + stage, true); };
  auto problem = std::make_shared<Problem>(std::move(names));

  RandomProblemOptions options;
  options.hidden = hidden;
  options.long_oneof = hidden > 6 && rng.coin();
  options.disjunctions = static_cast<int>(rng.below(hidden + 1));
  add_initial_condition(*problem, all_facts(hidden), options, rng);
  problem->initial.known.insert(at(0));
  for (int stage = 1; stage <= stages; ++stage) problem->initial.known.insert(~at(stage));
  if (any_conditions) problem->initial.known.insert(~flag);

  const auto somewhere = [&] { return rng.coin() ? Formula(true) : Formula(at(static_cast<int>(rng.below(stages)))); };
  const auto with_side_effects = [&](std::vector<Effect> effects) {
    for (std::uint64_t i = 0, count = any_conditions ? rng.below(3) : 0; i < count; ++i) {
      const Formula condition = random_formula(problem->formulas, static_cast<int>(rng.below(2)), rng);
      const int fact = rng.below(3) == 0 ? flag.fact() : static_cast<int>(rng.below(hidden));
      effects.push_back({condition, Literal(fact, rng.coin())});
    }
    return effects;
  };
  for (int fact = 0; fact < hidden; ++fact) {
    if (rng.below(3) > 0) problem->add_sensing_action("sense", somewhere(), fact);
  }
  for (int stage = 0; stage < stages; ++stage) {
    const Literal decisive(static_cast<int>(rng.below(hidden)), rng.coin());
    for (std::uint64_t way = 0, ways = 2 + rng.below(4); way < ways; ++way) {
      std::vector<Formula> required{at(stage)};
      if (way < 2) {
        required.emplace_back(way == 0 ? decisive : ~decisive);
      } else {
        for (int fact : some_of(all_facts(hidden), 2, rng)) required.emplace_back(Literal(fact, rng.coin()));
      }
      if (any_conditions && rng.below(4) == 0) required.emplace_back(Literal(flag.fact(), rng.coin()));
      if (any_conditions && rng.below(4) == 0) required.back() = random_formula(problem->formulas, 1, rng);
      std::vector<Effect> effects{{Formula(true), ~at(stage)}, {Formula(true), at(stage + 1)}};
      for (int fact : some_of(all_facts(hidden), 3, rng)) {
        effects.push_back({Formula(false), Literal(fact, rng.coin())});
      }
      problem->add_action("go", problem->formulas.conjunction(required), with_side_effects(std::move(effects)));
    }
  }
  for (int fact : some_of(all_facts(hidden), 2, rng)) {
    problem->add_action("set", somewhere(), with_side_effects({{Formula(true), Literal(fact, rng.coin())}}));
  }
  if (any_conditions) problem->add_action("signal", Formula(true), with_side_effects({{at(stages / 2), flag}}));
  problem->goal = at(stages);
  if (any_conditions && rng.below(4) == 0) {
    problem->goal = problem->formulas.disjunction({at(stages), random_formula(problem->formulas, 1, rng)});
  }
  return problem;
}

}  // namespace cpor
