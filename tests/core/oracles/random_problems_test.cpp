// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/random_problems.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <set>
#include <vector>

#include "oracles/explicit_belief.hpp"

using namespace cpor;

namespace {

int hidden_facts(const Problem& problem) {
  int count = 0;
  for (int fact = 0; fact < problem.facts(); ++fact) count += problem.is_hidden(fact) ? 1 : 0;
  return count;
}

/// Everything about a problem that is random.
std::vector<std::vector<int>> description(const Problem& problem) {
  std::vector<std::vector<int>> parts;
  const auto add = [&](Formula f) { parts.push_back(problem.formulas.to_postfix(f)); };
  for (int fact = 0; fact < problem.facts(); ++fact) parts.push_back({problem.initial.known.contains({fact, true})});
  for (Formula f : problem.initial.constraints) add(f);
  for (const auto& oneof : problem.initial.oneofs) {
    for (Literal l : oneof) add(l);
  }
  for (const Action& action : problem.actions) {
    add(action.precondition);
    for (const Write& write : action.writes) add(write.add), add(write.del);
    parts.push_back({action.observed.value_or(-1)});
  }
  add(problem.goal);
  return parts;
}

}  // namespace

TEST_CASE("random problems have the requested size and an initial state") {
  RandomProblemOptions options;
  options.oneofs = 2;
  options.disjunctions = 3;
  Rng rng(1);
  for (int round = 0; round < 200; ++round) {
    options.hidden = round % (options.facts + 1);
    options.effects = round % 4;
    const auto problem = random_problem(options, rng);
    CHECK(problem->facts() == options.facts);
    CHECK(hidden_facts(*problem) == options.hidden);
    CHECK(problem->initial.oneofs.size() == (options.hidden > 0 ? 2 : 0));
    CHECK(problem->initial.constraints.size() == (options.hidden > 0 ? 3 : 0));
    CHECK(problem->actions.size() == options.actions + options.sensing_actions);
    for (const Action& action : problem->actions) CHECK(action.writes.size() <= options.effects);
    CHECK(ExplicitBelief(problem, 1u << options.facts, std::make_shared<Run>()).consistent());
  }
}

TEST_CASE("a random corridor starts at its first stage, ends at its last one and has an initial state") {
  Rng rng(3);
  for (int round = 0; round < 50; ++round) {
    const int stages = 1 + round % 3, hidden = 2 + round % 4;
    const auto problem = random_corridor(stages, hidden, rng);
    CHECK(hidden_facts(*problem) == hidden);
    CHECK(problem->initial.known.contains({hidden, true}));
    CHECK(problem->goal == Formula(Literal(hidden + stages, true)));
    CHECK(ExplicitBelief(problem, 100, std::make_shared<Run>()).consistent());
  }
}

TEST_CASE("random problems have every kind of constraint") {
  RandomProblemOptions options;
  options.hidden = 7;
  options.facts = 8;
  options.long_oneof = true;
  Rng rng(4);
  bool repeated = false, opposite = false, compound = false;
  for (int round = 0; round < 50; ++round) {
    const auto problem = random_problem(options, rng);
    const std::vector<Literal>& oneof = problem->initial.oneofs.front();
    const std::set<Literal> different(oneof.begin(), oneof.end());
    std::set<int> facts;
    for (Literal l : oneof) facts.insert(l.fact());
    CHECK(facts.size() == options.hidden);
    repeated = repeated || oneof.size() > different.size();
    opposite = opposite || different.size() > facts.size();
    const std::vector<Formula> parts = problem->formulas.parts(problem->initial.constraints.front());
    compound = compound || std::any_of(parts.begin(), parts.end(),
                                       [&](Formula part) { return !problem->formulas.parts(part).empty(); });
    CHECK(ExplicitBelief(problem, 7, std::make_shared<Run>()).consistent());
  }
  CHECK(repeated);
  CHECK(opposite);
  CHECK(compound);
}

TEST_CASE("the same seed gives the same random problem") {
  Rng a(7), b(7), c(8);
  const auto problem = random_problem({}, a);
  CHECK(description(*problem) == description(*random_problem({}, b)));
  CHECK(description(*problem) != description(*random_problem({}, c)));
}

TEST_CASE("random problems keep within the features that are switched on") {
  RandomProblemOptions simple;
  simple.conditional_effects = false;
  simple.conflicting_effects = false;
  simple.formula_depth = 0;
  Rng rng(2);
  bool conditional = false, conflicting = false, nested = false;
  for (int round = 0; round < 100; ++round) {
    const auto problem = random_problem(simple, rng);
    CHECK(problem->formulas.as_literals(problem->goal));
    for (const Action& action : problem->actions) {
      CHECK(problem->formulas.as_literals(action.precondition));
      for (const Write& write : action.writes) CHECK(write.add == ~write.del);  // both are constants
    }

    const auto full = random_problem({}, rng);
    nested = nested || !full->formulas.as_literals(full->goal);
    for (const Action& action : full->actions) {
      for (const Write& write : action.writes) {
        conditional = conditional || full->formulas.kind(write.add) != FormulaPool::Kind::Constant;
        conflicting = conflicting || (write.add != Formula(false) && write.del != Formula(false));
      }
    }
  }
  CHECK(conditional);
  CHECK(conflicting);
  CHECK(nested);
}
