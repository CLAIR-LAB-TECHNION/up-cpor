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

ConjunctiveForm form_of(const Problem& problem, std::size_t growth = ConjunctiveForm::kGrowth) {
  Deadline deadline;
  return {problem, deadline, growth};
}

/// The number of helper operators.
int helpers_of(const ConjunctiveForm& form) {
  const auto is_helper = [](const ConjunctiveForm::Operator& op) { return !op.action; };
  return static_cast<int>(std::count_if(form.operators().begin(), form.operators().end(), is_helper));
}

/// The number of literals in all operators.
std::size_t size_of(const ConjunctiveForm& form) {
  std::size_t size = 0;
  for (const ConjunctiveForm::Operator& op : form.operators()) {
    size += op.precondition.size();
    for (const ConjunctiveForm::Effect& effect : op.effects) size += effect.condition.size() + effect.set.size();
  }
  return size;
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

/// An action that adds a fact in 12 of every 19 places and deletes it in the others, like a sensor.
Problem sensor(int places) {
  Problem problem(std::vector<std::string>(static_cast<std::size_t>(places) + 2, "f"));
  const Literal on(places, false), shown(places + 1, true);
  std::vector<Effect> effects;
  for (int place = 0; place < places; ++place) {
    const Formula condition = problem.formulas.conjunction({on, Literal(place, true)});
    effects.push_back({condition, place % 19 < 12 ? shown : ~shown});
  }
  problem.add_action("check", Formula(true), effects);
  return problem;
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

TEST_CASE("the condition of an effect is distributed if that takes few literals, and evaluated otherwise") {
  const ConjunctiveForm small = form_of(sensor(38));
  REQUIRE(small.operators().size() == 1);
  CHECK(small.operators()[0].effects.size() == 38);
  const ConjunctiveForm large = form_of(sensor(400));
  CHECK(helpers_of(large) == 1);
  CHECK(size_of(form_of(sensor(800))) < 2.1 * size_of(large));
}

TEST_CASE("a condition is not searched exhaustively for its terms") {
  // It holds if 9 pigeons are in 8 holes, each in one of its own.
  constexpr int kHoles = 8;
  Problem problem(std::vector<std::string>((kHoles + 1) * kHoles + 1, "f"));
  const auto is_in = [](int pigeon, int hole) { return Literal(pigeon * kHoles + hole, true); };
  std::vector<Formula> all;
  for (int pigeon = 0; pigeon <= kHoles; ++pigeon) {
    std::vector<Formula> somewhere;
    for (int hole = 0; hole < kHoles; ++hole) {
      somewhere.push_back(is_in(pigeon, hole));
      for (int other = 0; other < pigeon; ++other) {
        all.push_back(problem.formulas.disjunction({~is_in(pigeon, hole), ~is_in(other, hole)}));
      }
    }
    all.push_back(problem.formulas.disjunction(somewhere));
  }
  problem.add_action("a", Formula(true), {{problem.formulas.conjunction(all), {problem.facts() - 1, true}}});
  CHECK(helpers_of(form_of(problem)) == 1);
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
  problem.goal = Literal(0, true);
  Deadline deadline;
  deadline.start(0.0);
  CHECK_THROWS_AS(ConjunctiveForm(problem, deadline), Interrupted);
}
