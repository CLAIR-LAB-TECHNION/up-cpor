// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/conjunctive_form.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <string>

#include "core/allocations.hpp"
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

/// Whether every literal of a condition can hold, and says something new, after the literals before it.
bool is_simplified(const std::vector<Literal>& condition, LiteralSet holds) {
  return std::all_of(condition.begin(), condition.end(), [&](Literal l) {
    const bool is_open = !holds.contains(l) && !holds.contains(~l);
    holds.insert(l);
    return is_open;
  });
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

/// Taking an item takes a place that holds both the agent, who walks around, and the item.
Problem search(int places, bool in_goal) {
  Problem problem(std::vector<std::string>(2 * static_cast<std::size_t>(places) + 1, "f"));
  const Literal taken(2 * places, true);
  std::vector<Formula> found;
  for (int place = 0; place < places; ++place) {
    const Literal here(place, true), there((place + 1) % places, true);
    problem.add_action("move", here, {{Formula(true), ~here}, {Formula(true), there}});
    found.push_back(problem.formulas.conjunction({here, Literal(places + place, true)}));
  }
  const Formula somewhere = problem.formulas.disjunction(found);
  problem.add_action("take", in_goal ? Formula(true) : somewhere, {{Formula(true), taken}});
  problem.goal = in_goal ? problem.formulas.conjunction({taken, somewhere}) : Formula(taken);
  return problem;
}

/// The equivalence of f0, f1 and so on, where every part of the chain occurs twice in the next one.
Formula equivalence(FormulaPool& pool, int count) {
  Formula all(true);
  for (int i = 0; i < count; ++i) {
    const Literal next(i, true);
    all = pool.conjunction({pool.disjunction({~all, next}), pool.disjunction({all, ~next})});
  }
  return all;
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

TEST_CASE("the terms of a condition may take up to `growth` times its size") {
  Problem problem({"p", "q", "r", "s", "t", "u", "done"});
  const Literal p(0, true), q(1, true), r(2, true), s(3, true), t(4, true), u(5, true), done(6, true);
  FormulaPool& pool = problem.formulas;
  const auto helpers_for = [&](Formula condition, std::size_t growth) {
    problem.actions.clear();
    problem.add_action("a", Formula(true), {{condition, done}});
    return helpers_of(form_of(problem, growth));
  };
  // The size is 6. There are 2 branches for the first disjunction and 4 for the second, with 3 each: 18.
  const Formula two = pool.conjunction({pool.disjunction({p, q}), pool.disjunction({r, s})});
  CHECK(helpers_for(two, 3) == 0);
  CHECK(helpers_for(two, 2) == 1);
  // One more literal: 7, and 6 branches with 4 each.
  const Formula with_literal = pool.conjunction({t, two});
  CHECK(helpers_for(with_literal, 4) == 0);
  CHECK(helpers_for(with_literal, 3) == 1);
  // The size is 9. There are 2 branches with 3, and 3 branches with 4, one of them for the inner conjunction.
  const Formula inner = pool.conjunction({r, pool.disjunction({s, u})});
  const Formula nested = pool.conjunction({t, pool.disjunction({p, q, inner})});
  CHECK(helpers_for(nested, 2) == 0);
  CHECK(helpers_for(nested, 1) == 2);  // one for each level
  // The branches count although they all end in a contradiction.
  const Formula never = pool.conjunction(
      {pool.disjunction({p, q}), pool.disjunction({p, ~q}), pool.disjunction({~p, q}), pool.disjunction({~p, ~q})});
  CHECK(helpers_for(never, 1) == 0);
  CHECK(helpers_for(never, 0) == 1);
}

TEST_CASE("the conditions of the effects are simplified under the precondition, and each occurs once") {
  Problem problem({"p", "q", "r", "s"});
  const Literal p(0, true), q(1, true), r(2, true), s(3, true);
  FormulaPool& pool = problem.formulas;
  problem.add_action("a", p,
                     {{pool.conjunction({p, q}), r}, {~p, q}, {pool.conjunction({q, pool.disjunction({p, r})}), s}});
  problem.add_action("b", Formula(true),
                     {{pool.conjunction({p, q}), r}, {pool.conjunction({p, pool.disjunction({~p, q})}), s}});
  const ConjunctiveForm form = form_of(problem);
  REQUIRE(form.operators().size() == 2);
  REQUIRE(form.operators()[0].effects.size() == 1);
  CHECK(form.operators()[0].effects[0].condition == std::vector<Literal>{q});
  CHECK(form.operators()[0].effects[0].set == std::vector<Literal>{r, s});
  REQUIRE(form.operators()[1].effects.size() == 1);
  CHECK(form.operators()[1].effects[0].condition == std::vector<Literal>{p, q});
  CHECK(form.operators()[1].effects[0].set == std::vector<Literal>{r, s});
}

TEST_CASE("a required disjunction is kept up to date with an effect only where it can change") {
  constexpr int kPlaces = 20;
  Problem problem(std::vector<std::string>(kPlaces + 1, "f"));
  const Literal first(0, true), leaves(kPlaces, true);
  problem.goal = first;
  for (int i = 1; i < kPlaces; ++i) problem.goal = problem.formulas.disjunction({problem.goal, Literal(i, true)});
  problem.add_action("leave", Formula(true), {{leaves, ~first}});
  problem.add_action("enter", Formula(true), {{leaves, first}});
  problem.add_action("jump", Formula(true), {{Formula(true), first}});
  const ConjunctiveForm form = form_of(problem);
  REQUIRE(form.operators().size() == 3);
  // It is false after leaving the first place, or not being there, if all other places are empty.
  CHECK(form.operators()[0].effects.size() == 1 + 2);
  CHECK(form.operators()[1].effects.size() <= 1 + 2);
  CHECK(form.operators()[2].effects.size() == 1);  // it is true afterwards, whatever it was before
}

TEST_CASE("a formula and its negation share a variable") {
  Problem problem({"p", "q", "r", "s"});
  FormulaPool& pool = problem.formulas;
  const Literal r(2, true), s(3, true);
  const Formula both = pool.conjunction({Literal(0, true), Literal(1, true)});
  problem.goal = pool.conjunction({pool.disjunction({r, both}), pool.disjunction({~r, pool.conjunction({s, ~both})})});
  // The facts, the goal's two disjunctions, their two conjunctions, and what is true between a helper and its action.
  CHECK(form_of(problem).variables() == 4 + 2 + 2 + 1);
}

TEST_CASE("a required disjunction is evaluated by a helper operator if keeping it up to date takes too much") {
  for (bool in_goal : {false, true}) {
    CAPTURE(in_goal);
    // With n places, the size of the problem is 8 n + 4, or 8 n + 6 with the disjunction in the goal, and the upkeep of
    // the disjunction is n^2 + 16 n. That is up to 8 times the size as long as n is at most 48.
    CHECK(helpers_of(form_of(search(48, in_goal))) == 0);
    CHECK(helpers_of(form_of(search(49, in_goal))) == 1);
    const ConjunctiveForm large = form_of(search(200, in_goal));
    CHECK(helpers_of(large) == 1);
    CHECK_FALSE(large.operators()[in_goal ? 201 : 200].action);
    CHECK(size_of(form_of(search(400, in_goal))) < 2.1 * size_of(large));
  }
}

TEST_CASE("disjunctions are kept up to date as long as that takes up to `growth` times the size of the problem") {
  const auto helpers_for = [](int disjunctions, Literal shared, int writers, bool all_written, std::size_t growth) {
    Problem problem(std::vector<std::string>(static_cast<std::size_t>(disjunctions) + 1, "f"));
    std::vector<Formula> all;
    std::vector<Effect> effects{{Formula(true), shared}};
    for (int i = 1; i <= disjunctions; ++i) {
      all.push_back(problem.formulas.disjunction({shared, Literal(i, true)}));
      if (all_written) effects.push_back({Formula(true), Literal(i, true)});
    }
    problem.goal = problem.formulas.conjunction(all);
    for (int i = 0; i < writers; ++i) problem.add_action("write", Formula(true), effects);
    return helpers_of(form_of(problem, growth));
  };
  for (bool value : {false, true}) {
    CAPTURE(value);
    const Literal shared(0, value);
    // The action has size 3, namely its precondition and two conditions of the effect. A goal with n disjunctions of
    // two literals has size 1 + 3 * n. The upkeep of each is 4, the two conditions and one action for each literal.
    CHECK(helpers_for(4, shared, 1, false, 1) == 0);  // 4 * 4 of 3 + 13
    CHECK(helpers_for(5, shared, 1, false, 1) == 1);  // 5 * 4 of 3 + 16
  }
  // Each of the two actions has size 5 and writes both literals of the only disjunction, but counts once for it.
  CHECK(helpers_for(1, Literal(0, true), 2, true, 1) == 0);   // 2 * 4 + 2 * 2 of 10 + 3
  CHECK(helpers_for(9, Literal(0, true), 0, false, 0) == 0);  // no action changes them, so that takes nothing

  // Only the second disjunction would take something, and the ones before and after it are kept all the same.
  Problem problem(std::vector<std::string>(6, "f"));
  for (int i : {0, 2, 4}) {
    const Formula either = problem.formulas.disjunction({Literal(i, true), Literal(i + 1, true)});
    problem.add_action("needs either", either, {{Formula(true), Literal(2, true)}});
  }
  CHECK(helpers_of(form_of(problem, 0)) == 1);
}

TEST_CASE("many disjunctions that share a fact are kept up to date only as far as the problem stays small") {
  const auto problem_with = [](int count, bool one_writer) {
    const Literal shared(0, true);
    Problem problem(std::vector<std::string>(2 * static_cast<std::size_t>(count) + 1, "f"));
    std::vector<Formula> all;
    for (int i = 1; i <= count; ++i) {
      std::vector<Effect> effects;
      if (!one_writer) effects.push_back({Formula(true), Literal(0, i % 2 == 0)});
      problem.add_action("needs either", problem.formulas.disjunction({shared, Literal(i, true)}), effects);
      all.push_back(Literal(count + i, true));
    }
    problem.add_action("writes under a long condition", Formula(true), {{problem.formulas.conjunction(all), shared}});
    return problem;
  };
  for (bool one_writer : {false, true}) {
    CAPTURE(one_writer);
    const ConjunctiveForm form = form_of(problem_with(100, one_writer));
    CHECK(helpers_of(form) > 0);
    CHECK(helpers_of(form) < 100);
    CHECK(size_of(form_of(problem_with(200, one_writer))) < 2.1 * size_of(form));
  }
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

TEST_CASE("formulas that share their parts are not unfolded") {
  const auto problem_with = [](int count) {
    Problem problem(std::vector<std::string>(static_cast<std::size_t>(count) + 1, "f"));
    const Formula all = equivalence(problem.formulas, count);
    problem.add_action("needs", all, {{Formula(true), Literal(0, false)}});
    problem.add_action("reads", Formula(true), {{all, Literal(count, true)}});
    problem.goal = ~all;
    return problem;
  };
  for (std::size_t growth : {std::size_t{0}, ConjunctiveForm::kGrowth}) {
    CAPTURE(growth);
    CHECK(size_of(form_of(problem_with(40), growth)) < 2.1 * size_of(form_of(problem_with(20), growth)));
  }
}

TEST_CASE("a formula that several disjunctions come down to is required once") {
  constexpr int kDepth = 15;
  Problem problem(std::vector<std::string>(kDepth + 3, "f"));
  FormulaPool& pool = problem.formulas;
  Formula f = pool.disjunction({Literal(kDepth, true), Literal(kDepth + 1, true)});
  std::vector<Formula> all;
  for (int i = 0; i < kDepth; ++i) {
    const Literal shown(i, true), other(kDepth + 2, true);
    f = pool.conjunction({pool.disjunction({shown, f}), pool.disjunction({shown, other, f})});
    all.insert(all.end(), {~shown, ~other});
  }
  all.push_back(f);
  problem.add_action("a", pool.conjunction(all), {});
  CHECK(size_of(form_of(problem)) < 100);
}

TEST_CASE("what a precondition implies step by step is required as literals") {
  Problem problem({"p", "q", "r", "s"});
  const Literal p(0, true), q(1, true), r(2, true), s(3, true);
  FormulaPool& pool = problem.formulas;
  problem.add_action(
      "a", pool.conjunction({p, pool.disjunction({~p, q}), pool.disjunction({~q, r}), pool.disjunction({~r, s})}), {});
  const ConjunctiveForm form = form_of(problem);
  CHECK(form.variables() == 4 + 1);
  CHECK(form.operators().front().precondition.size() == 4 + 1);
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

TEST_CASE("random problems: the operators do what the actions do in every state, and their conditions are simplified") {
  constexpr int kFacts = 8;
  Rng rng(1);
  int helpers = 0, defined = 0, evaluated_goals = 0;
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
    const ConjunctiveForm form = form_of(problem, round % 2 == 0 ? ConjunctiveForm::kGrowth : 0);
    helpers += helpers_of(form);
    evaluated_goals += !form.operators().empty() && !form.operators().back().action ? 1 : 0;
    for (const ConjunctiveForm::Operator& op : form.operators()) {
      if (!op.action) continue;
      LiteralSet required(form.variables());
      REQUIRE(is_simplified(op.precondition, required));
      for (Literal l : op.precondition) required.insert(l);
      for (const ConjunctiveForm::Effect& effect : op.effects) REQUIRE(is_simplified(effect.condition, required));
    }
    for (unsigned bits = 0; bits < (1u << kFacts); ++bits) {
      State state(kFacts);
      for (int f = 0; f < kFacts; ++f) state.assign({f, ((bits >> f) & 1) != 0});
      const State start = form.extend(state);
      for (int v = kFacts; v < form.variables(); ++v) defined += start[v] ? 1 : 0;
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
      // Any operators after those of the last action evaluate the goal.
      REQUIRE((applicable && satisfies(current, form.goal())) == holds(problem.formulas, problem.goal, state));
    }
  }
  CHECK(helpers > 0);
  CHECK(defined > 0);
  CHECK(evaluated_goals > 0);
}

TEST_CASE("the work between two looks at the deadline is at most linear in the size of the problem") {
  const auto check = [](const std::string& name, const std::function<void(Problem&, int)>& fill) {
    const auto work_for = [&](int size, std::size_t growth) {
      Problem problem(std::vector<std::string>(50 * static_cast<std::size_t>(size), "f"));
      fill(problem, size);
      return longest_work([&](Deadline& deadline) { ConjunctiveForm(problem, deadline, growth); });
    };
    for (std::size_t growth : {std::size_t{0}, ConjunctiveForm::kGrowth}) {
      CAPTURE(name);
      CAPTURE(growth);
      CHECK(work_for(200, growth) < 3 * work_for(100, growth));
    }
  };
  const auto either = [](Problem& problem, int first, int second) {
    return problem.formulas.disjunction({Literal(first, true), Literal(second, true)});
  };
  check("many actions that need a disjunction and change nothing", [&](Problem& problem, int size) {
    for (int i = 0; i < size; ++i) problem.add_sensing_action("a", either(problem, 2 * i, 2 * i + 1), 0);
  });
  check("many actions that change every disjunction of the goal", [&](Problem& problem, int size) {
    std::vector<Formula> all;
    for (int i = 1; i <= size; ++i) all.push_back(either(problem, 0, i));
    problem.goal = problem.formulas.conjunction(all);
    for (int i = 0; i < 4 * size; ++i) problem.add_action("a", Formula(true), {{Formula(true), Literal(0, true)}});
  });
  check("one action that changes every disjunction of the goal", [&](Problem& problem, int size) {
    std::vector<Formula> all;
    std::vector<Effect> effects;
    for (int i = 0; i < size; ++i) {
      all.push_back(either(problem, 2 * i, 2 * i + 1));
      effects.push_back({Formula(true), Literal(2 * i, true)});
    }
    problem.goal = problem.formulas.conjunction(all);
    problem.add_action("a", Formula(true), effects);
  });
  check("many disjunctions of the goal with the same long part", [](Problem& problem, int size) {
    std::vector<Formula> literals, all;
    for (int i = 0; i < size; ++i) literals.push_back(Literal(i, true));
    const Formula part = problem.formulas.conjunction(literals);
    for (int i = 0; i < size; ++i) all.push_back(problem.formulas.disjunction({Literal(size + i, true), part}));
    problem.goal = problem.formulas.conjunction(all);
  });
  check("many actions with the same long condition", [](Problem& problem, int size) {
    std::vector<Formula> all;
    for (int i = 1; i <= size; ++i) all.push_back(Literal(i, true));
    const Formula condition = problem.formulas.conjunction(all);
    for (int i = 0; i < size; ++i) problem.add_action("a", Formula(true), {{condition, Literal(0, true)}});
  });
}

TEST_CASE("rewriting a problem can be interrupted") {
  Problem problem({"p"});
  problem.goal = Literal(0, true);
  Deadline deadline;
  deadline.start(0.0);
  CHECK_THROWS_AS(ConjunctiveForm(problem, deadline), Interrupted);
}
