// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/conjunctive_form.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "core/sdr/random_formula.hpp"
#include "model/transition.hpp"
#include "util/errors.hpp"
#include "util/rng.hpp"

using namespace cpor;

namespace {

ConjunctiveForm form_of(const Problem& problem) {
  Deadline deadline;
  return {problem, deadline};
}

bool satisfies(const State& state, const std::vector<Literal>& literals) {
  return std::all_of(literals.begin(), literals.end(), [&](Literal l) { return state.satisfies(l); });
}

State apply(const ConjunctiveForm::Operator& op, const State& state) {
  State next = state;
  LiteralSet assigned(state.facts());
  for (const ConjunctiveForm::Effect& effect : op.effects) {
    if (!satisfies(state, effect.condition)) continue;
    for (Literal l : effect.set) {
      REQUIRE_FALSE(assigned.contains(~l));
      assigned.insert(l);
      next.assign(l);
    }
  }
  return next;
}

/// The conjunction of (f0 or f1), (f2 or f3) and so on.
Formula clauses(FormulaPool& pool, int count) {
  Formula all(true);
  for (int i = 0; i < count; ++i) {
    all = pool.conjunction({all, pool.disjunction({Literal(2 * i, true), Literal(2 * i + 1, true)})});
  }
  return all;
}

}  // namespace

TEST_CASE("conditions that contradict each other are distributed without growth") {
  // One fact with 12 adding and 7 deleting conditions, like a sensor that depends on the place.
  Problem problem(std::vector<std::string>(21, "f"));
  const Literal on(19, false), sensor(20, true);
  std::vector<Effect> effects;
  for (int place = 0; place < 19; ++place) {
    const Formula condition = problem.formulas.conjunction({on, Literal(place, true)});
    effects.push_back({condition, place < 12 ? sensor : ~sensor});
  }
  problem.add_action("check", Formula(true), effects);
  const ConjunctiveForm form = form_of(problem);
  REQUIRE(form.operators().size() == 1);
  CHECK(form.operators()[0].effects.size() == 19);
}

TEST_CASE("a precondition simplifies the conditions of the effects") {
  Problem problem({"p", "q", "r"});
  const Literal p(0, true), q(1, true), r(2, true);
  problem.add_action("a", p, {{problem.formulas.conjunction({p, q}), r}, {~p, q}});
  const ConjunctiveForm form = form_of(problem);
  REQUIRE(form.operators().size() == 1);
  REQUIRE(form.operators()[0].effects.size() == 1);
  CHECK(form.operators()[0].effects[0].condition == std::vector<Literal>{q});
  CHECK(form.operators()[0].effects[0].set == std::vector<Literal>{r});
}

TEST_CASE("a required disjunction is kept up to date with an effect only where it can change") {
  constexpr int kPlaces = 20;
  Problem problem(std::vector<std::string>(kPlaces + 1, "f"));
  const Literal first(0, true), leaves(kPlaces, true);
  problem.goal = first;
  for (int i = 1; i < kPlaces; ++i) problem.goal = problem.formulas.disjunction({problem.goal, Literal(i, true)});
  problem.add_action("leave", Formula(true), {{leaves, ~first}});
  problem.add_action("enter", Formula(true), {{leaves, first}});
  const ConjunctiveForm form = form_of(problem);
  REQUIRE(form.operators().size() == 2);
  CHECK(form.goal().size() == 1);
  // It is false after leaving the first place, or not being there, if all other places are empty.
  CHECK(form.operators()[0].effects.size() == 1 + 2);
  CHECK(form.operators()[1].effects.size() <= 1 + 2);
}

TEST_CASE("a condition with more terms than parts takes one helper operator for each level") {
  constexpr int kClauses = 30;
  Problem problem(std::vector<std::string>(2 * kClauses + 1, "f"));
  const Literal done(2 * kClauses, true);
  FormulaPool& pool = problem.formulas;
  problem.add_action("one level", Formula(true), {{clauses(pool, kClauses), done}});
  problem.add_action("two levels", Formula(true), {{pool.disjunction({done, clauses(pool, kClauses)}), done}});
  problem.add_action("other", Formula(true), {});
  const ConjunctiveForm form = form_of(problem);
  std::vector<std::optional<int>> actions;
  std::size_t effects = 0;
  for (const ConjunctiveForm::Operator& op : form.operators()) {
    actions.push_back(op.action);
    effects += op.effects.size();
  }
  CHECK(actions == std::vector<std::optional<int>>{std::nullopt, 0, std::nullopt, std::nullopt, 1, 2});
  CHECK(effects < 5 * kClauses);

  // Between a helper operator and its action nothing else can run.
  const State between = apply(form.operators()[0], form.extend(State(problem.facts())));
  std::vector<bool> applicable;
  for (const ConjunctiveForm::Operator& op : form.operators())
    applicable.push_back(satisfies(between, op.precondition));
  CHECK(applicable == std::vector<bool>{false, true, false, false, false, false});
}

TEST_CASE("contradictory preconditions and goals") {
  Problem problem({"p", "q"});
  const Literal p(0, true), q(1, true);
  FormulaPool& pool = problem.formulas;
  const Formula contradiction = pool.conjunction({p, pool.disjunction({~p, q}), pool.disjunction({~p, ~q})});
  problem.add_action("never", contradiction, {{Formula(true), q}});
  problem.goal = contradiction;
  const ConjunctiveForm form = form_of(problem);
  CHECK(form.operators().empty());
  for (bool value : {false, true}) {
    State state(2);
    state.assign({0, value});
    CHECK_FALSE(satisfies(form.extend(state), form.goal()));
  }
}

TEST_CASE("random problems: the operators do what the actions do in every state") {
  constexpr int kFacts = 8;
  Rng rng(1);
  int helpers = 0, defined = 0;
  for (int round = 0; round < 150; ++round) {
    Problem problem(std::vector<std::string>(kFacts, "f"));
    const auto formula = [&] { return random_formula(problem.formulas, rng, 1 + rng.below(3), rng.coin()); };
    for (int a = 0; a < 2; ++a) {
      std::vector<Effect> effects;
      for (std::uint64_t i = 0, n = 1 + rng.below(4); i < n; ++i) {
        effects.push_back({formula(), Literal(static_cast<int>(rng.below(kFacts)), rng.coin())});
      }
      problem.add_action("a", formula(), effects);
    }
    problem.goal = formula();
    const ConjunctiveForm form = form_of(problem);
    helpers += static_cast<int>(form.operators().size()) - 2;
    defined += form.variables() - kFacts;
    for (unsigned bits = 0; bits < (1u << kFacts); ++bits) {
      State state(kFacts);
      for (int f = 0; f < kFacts; ++f) state.assign({f, ((bits >> f) & 1) != 0});
      const State start = form.extend(state);
      REQUIRE(satisfies(start, form.goal()) == holds(problem.formulas, problem.goal, state));
      State current = start;
      bool applicable = true;
      for (const ConjunctiveForm::Operator& op : form.operators()) {
        applicable = applicable && satisfies(current, op.precondition);
        if (applicable) current = apply(op, current);
        if (!op.action) continue;
        const Action& action = problem.actions[*op.action];
        REQUIRE(applicable == holds(problem.formulas, action.precondition, state));
        if (applicable) REQUIRE(current == form.extend(progress(problem.formulas, action, state)));
        current = start;
        applicable = true;
      }
    }
  }
  CHECK(helpers > 0);
  CHECK(defined > 0);
}

TEST_CASE("rewriting a problem can be interrupted") {
  Problem problem({"p"});
  problem.add_action("a", Formula(true), {{Formula(true), {0, true}}});
  Deadline deadline;
  deadline.start(0.0);
  CHECK_THROWS_AS(ConjunctiveForm(problem, deadline), Interrupted);
}
