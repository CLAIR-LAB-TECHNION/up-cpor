// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/knowledge_translation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "core/sdr/random_formula.hpp"
#include "model/transition.hpp"
#include "util/errors.hpp"
#include "util/rng.hpp"

using namespace cpor;

namespace {

/// The current states of the worlds that the observations have not refuted, s' first.
using States = std::vector<State>;
using Plan = std::vector<int>;

KnowledgeTranslation translate(const Problem& problem, const States& states,
                               std::size_t growth = ConjunctiveForm::kGrowth) {
  std::vector<World> worlds;
  for (const State& state : states) worlds.push_back({state, state});
  Deadline deadline;
  return {ConjunctiveForm(problem, deadline, growth), worlds, deadline};
}

/// The state in which exactly `facts` are true.
State state_of(const Problem& problem, const std::vector<int>& facts) {
  State state(problem.facts());
  for (int fact : facts) state.assign({fact, true});
  return state;
}

/// Executes a classical task by its definition.
class TaskRunner {
 public:
  using Facts = std::vector<bool>;

  explicit TaskRunner(const KnowledgeTranslation& translation) : task_(translation.task()) {
    for (int op = 0; op < static_cast<int>(task_.operators.size()); ++op) {
      const Plan actions = translation.actions_of({op});
      action_.push_back(actions.empty() ? -1 : actions.front());
    }
  }

  /// All states of the task before the first action, whichever helper operators have run.
  std::set<Facts> start() const {
    Facts facts(static_cast<std::size_t>(task_.facts));
    for (int fact : task_.initial) facts[fact] = true;
    return with_helpers({facts});
  }

  /// All states after `action`, which is applied in one of `states`, whichever helper operators have run after it.
  std::set<Facts> after(int action, const std::set<Facts>& states) const {
    std::vector<Facts> next;
    for (const Facts& facts : states) apply(action, facts, next);
    return with_helpers(std::move(next));
  }

  bool reaches_goal(const std::set<Facts>& states) const {
    return std::any_of(states.begin(), states.end(), [&](const Facts& facts) { return holds(task_.goal, facts); });
  }

 private:
  static bool holds(const std::vector<int>& condition, const Facts& facts) {
    return std::all_of(condition.begin(), condition.end(), [&](int fact) { return facts[fact]; });
  }

  std::set<Facts> with_helpers(std::vector<Facts> open) const {
    std::set<Facts> reached;
    while (!open.empty()) {
      const Facts facts = std::move(open.back());
      open.pop_back();
      if (reached.insert(facts).second) apply(-1, facts, open);
    }
    return reached;
  }

  void apply(int action, const Facts& facts, std::vector<Facts>& results) const {
    for (std::size_t i = 0; i < task_.operators.size(); ++i) {
      if (action_[i] != action || !holds(task_.operators[i].precondition, facts)) continue;
      Facts next = facts;
      for (const ClassicalTask::Effect& effect : task_.operators[i].effects) {
        if (!holds(effect.condition, facts)) continue;
        for (int fact : effect.del) next[fact] = false;
      }
      for (const ClassicalTask::Effect& effect : task_.operators[i].effects) {
        if (!holds(effect.condition, facts)) continue;
        for (int fact : effect.add) next[fact] = true;
      }
      results.push_back(std::move(next));
    }
  }

  const ClassicalTask& task_;
  std::vector<int> action_;
};

/// All shortest action sequences that solve the task, if one with at most `length` actions does.
std::vector<Plan> shortest_plans(const Problem& problem, const States& states, int length = 8) {
  const KnowledgeTranslation translation = translate(problem, states);
  const TaskRunner runner(translation);
  std::vector<std::pair<Plan, std::set<TaskRunner::Facts>>> open{{{}, runner.start()}};
  std::set<std::set<TaskRunner::Facts>> seen;
  for (int i = 0; i <= length; ++i) {
    std::vector<Plan> plans;
    decltype(open) next;
    for (const auto& [plan, facts] : open) seen.insert(facts);
    for (const auto& [plan, facts] : open) {
      if (runner.reaches_goal(facts)) plans.push_back(plan);
      for (int a = 0; a < static_cast<int>(problem.actions.size()); ++a) {
        std::set<TaskRunner::Facts> after = runner.after(a, facts);
        if (after.empty() || seen.count(after) > 0) continue;
        next.emplace_back(plan, std::move(after));
        next.back().first.push_back(a);
      }
    }
    if (!plans.empty()) return plans;
    open = std::move(next);
  }
  return {};
}

/// Compares the translation with the definition on every sequence of actions up to a length.
class Comparison {
 public:
  /// The first `changing` actions of the problem are tried at every step. The others change nothing and are only tried
  /// as the last one.
  Comparison(const Problem& problem, const States& states, std::size_t changing, int length, std::size_t growth)
      : problem_(problem),
        translation_(translate(problem, states, growth)),
        runner_(translation_),
        changing_(changing) {
    compare(states, runner_.start(), length);
  }

  int facts() const { return translation_.task().facts; }
  int plans() const { return plans_; }
  int helpers() const {
    const int operators = static_cast<int>(translation_.task().operators.size());
    int helpers = 0;
    for (int op = 0; op < operators; ++op) helpers += translation_.actions_of({op}).empty() ? 1 : 0;
    return helpers;
  }

 private:
  bool all_satisfy(const States& states, Formula f) const {
    return std::all_of(states.begin(), states.end(), [&](const State& s) { return holds(problem_.formulas, f, s); });
  }

  States after(const Action& action, const States& states) const {
    States next;
    for (const State& state : states) {
      if (!action.observed) {
        next.push_back(progress(problem_.formulas, action, state));
      } else if (state[*action.observed] == states.front()[*action.observed]) {
        next.push_back(state);
      }
    }
    return next;
  }

  void compare(const States& states, const std::set<TaskRunner::Facts>& facts, int length) {
    const bool is_plan = all_satisfy(states, problem_.goal);
    REQUIRE(runner_.reaches_goal(facts) == is_plan);
    plans_ += is_plan ? 1 : 0;
    if (length == 0) return;
    for (std::size_t a = 0; a < problem_.actions.size(); ++a) {
      const Action& action = problem_.actions[a];
      const std::set<TaskRunner::Facts> next = runner_.after(static_cast<int>(a), facts);
      const bool applicable = all_satisfy(states, action.precondition);
      REQUIRE(next.empty() != applicable);
      if (applicable && a < changing_) compare(after(action, states), next, length - 1);
    }
  }

  const Problem& problem_;
  KnowledgeTranslation translation_;
  TaskRunner runner_;
  std::size_t changing_;
  int plans_ = 0;
};

/// A file is in directory a or b, and the goal is to have it in the root.
struct Files : Problem {
  enum Fact : std::uint8_t { InRoot, InA, InB, AtRoot, AtA, AtB };
  enum Name : std::uint8_t { DownA, UpA, LookA, MoveA, DownB, UpB, LookB, MoveB };

  Files() : Problem({"in-root", "in-a", "in-b", "at-root", "at-a", "at-b"}) {
    const auto is = [](int fact) { return Literal(fact, true); };
    for (const auto& [at, in] : {std::pair(AtA, InA), std::pair(AtB, InB)}) {
      add_action("down", is(AtRoot), {{Formula(true), is(at)}, {Formula(true), ~is(AtRoot)}});
      add_action("up", is(at), {{Formula(true), is(AtRoot)}, {Formula(true), ~is(at)}});
      add_sensing_action("look", is(at), in);
      add_action("move", formulas.conjunction({is(at), is(in)}),
                 {{Formula(true), is(InRoot)}, {Formula(true), ~is(in)}});
    }
    goal = is(InRoot);
  }
  States worlds() const { return {state_of(*this, {AtRoot, InA}), state_of(*this, {AtRoot, InB})}; }
};

}  // namespace

TEST_CASE("a world is refuted by sensing before an action that would fail in it") {
  const Files files;
  CHECK(shortest_plans(files, files.worlds()) == std::vector<Plan>{{Files::DownA, Files::LookA, Files::MoveA}});
}

TEST_CASE("only facts that can differ between the worlds have a copy for each") {
  const Files files;
  States worlds = files.worlds();
  const KnowledgeTranslation translation = translate(files, worlds);
  const ClassicalTask& task = translation.task();
  Plan operators(task.operators.size());
  std::iota(operators.begin(), operators.end(), 0);
  CHECK(translation.actions_of(operators).size() == operators.size());  // no helpers
  CHECK(task.operators.front().effects.size() == 1);                    // "down" only writes facts of the agent
  worlds.push_back(state_of(files, {Files::AtRoot}));
  // The new world has its own "in-a", "in-b" and "not refuted".
  CHECK(translate(files, worlds).task().facts == task.facts + 3);
}

TEST_CASE("a difference between the worlds spreads through conditional effects, whatever the order of the actions") {
  for (const std::vector<int>& order : {std::vector<int>{0, 1, 2}, {2, 1, 0}, {1, 2, 0}}) {
    Problem problem({"0", "1", "2", "3"});
    for (int fact : order) problem.add_action("copy", Formula(true), {{Literal(fact, true), Literal(fact + 1, true)}});
    problem.goal = Literal(3, true);
    CHECK(translate(problem, {state_of(problem, {0}), state_of(problem, {})}).task().goal.size() == 2);
    CHECK(translate(problem, {state_of(problem, {0}), state_of(problem, {0})}).task().goal.size() == 1);
  }
}

TEST_CASE("the task leaves out operators and effects that are never used and effects on facts that nothing reads") {
  Problem problem({"p", "q", "never", "unread", "done", "dream"});
  const Literal p(0, true), q(1, true), never(2, true), unread(3, true), done(4, true), dream(5, true);
  FormulaPool& pool = problem.formulas;
  problem.add_action("impossible", pool.conjunction({p, never}), {{Formula(true), done}, {q, dream}});
  problem.add_action("finish", p, {{Formula(true), done}, {Formula(true), q}, {pool.conjunction({q, never}), ~p}});
  problem.add_action("useless", p, {{Formula(true), p}, {q, unread}});
  problem.add_action("impossible too", dream, {{Formula(true), done}});
  problem.goal = done;
  const KnowledgeTranslation translation = translate(problem, {state_of(problem, {0})});
  const ClassicalTask& task = translation.task();
  REQUIRE(task.operators.size() == 2);
  CHECK(translation.actions_of({0, 1}) == Plan{1, 2});
  CHECK_THROWS_AS(translation.actions_of({2}), std::out_of_range);
  CHECK(task.operators[0].effects.size() == 1);
  CHECK(task.operators[1].effects.empty());
}

TEST_CASE("a disjunctive goal") {
  Files files;
  const auto goal = [&](int fact) {
    return files.formulas.disjunction({Literal(Files::InRoot, true), Literal(fact, true)});
  };
  files.goal = goal(Files::AtRoot);
  CHECK(shortest_plans(files, files.worlds()) == std::vector<Plan>{{}});
  files.goal = goal(Files::AtB);
  CHECK(shortest_plans(files, files.worlds()) == std::vector<Plan>{{Files::DownB}});
}

TEST_CASE("a conditional effect prepares the observation that tells the worlds apart") {
  // Medicine for one illness kills a patient with the other. Only a stained sample tells them apart.
  Problem problem({"ill-1", "ill-2", "stained", "cured", "dead"});
  const Literal ill1(0, true), ill2(1, true), stained(2, true), cured(3, true), dead(4, true);
  problem.add_action("stain", Formula(true), {{ill1, stained}});
  problem.add_sensing_action("inspect", Formula(true), stained.fact());
  problem.add_action("medicate-1", ~dead, {{ill1, cured}, {~ill1, dead}});
  problem.add_action("medicate-2", ~dead, {{ill2, cured}, {~ill2, dead}});
  problem.goal = problem.formulas.conjunction({cured, ~dead});
  // Death in the refuted world does not matter, so the medicine may come first.
  CHECK(shortest_plans(problem, {state_of(problem, {0}), state_of(problem, {1})}) ==
        std::vector<Plan>{{0, 1, 2}, {0, 2, 1}, {2, 0, 1}});
}

TEST_CASE("blocks in one of two configurations") {
  constexpr int kBlocks = 3;
  const auto clear = [](int b) { return Literal(b, true); };
  const auto on_table = [](int b) { return Literal(kBlocks + b, true); };
  const auto on = [](int a, int b) { return Literal((2 + a) * kBlocks + b, true); };
  Problem problem(std::vector<std::string>(std::size_t{2 + kBlocks} * kBlocks, "f"));
  FormulaPool& pool = problem.formulas;
  std::set<int> moves, observations;
  const auto move = [&](const std::vector<Formula>& precondition, std::initializer_list<Literal> effects) {
    std::vector<Effect> unconditional;
    for (Literal l : effects) unconditional.push_back({Formula(true), l});
    moves.insert(static_cast<int>(problem.actions.size()));
    problem.add_action("move", pool.conjunction(precondition), unconditional);
  };
  for (int f = 0; f < problem.facts(); ++f) {
    observations.insert(f);
    problem.add_sensing_action("sense", Formula(true), f);
  }
  for (int a = 0; a < kBlocks; ++a) {
    for (int b = 0; b < kBlocks; ++b) {
      if (a == b) continue;
      move({clear(a), on(a, b)}, {on_table(a), ~on(a, b), clear(b)});
      move({clear(a), clear(b), on_table(a)}, {on(a, b), ~on_table(a), ~clear(b)});
      const int c = kBlocks - a - b;
      move({clear(a), clear(c), on(a, b)}, {on(a, c), ~on(a, b), clear(b), ~clear(c)});
    }
  }
  problem.goal = pool.conjunction({on(1, 0), on(2, 1)});
  const auto tower = [&](int top, int bottom) {
    return state_of(problem, {clear(0).fact(), on_table(0).fact(), clear(top).fact(), on(top, bottom).fact(),
                              on_table(bottom).fact()});
  };
  const std::vector<Plan> plans = shortest_plans(problem, {tower(2, 1), tower(1, 2)});
  REQUIRE_FALSE(plans.empty());
  for (const Plan& plan : plans) {
    const auto count_in = [&](const std::set<int>& actions) {
      return std::count_if(plan.begin(), plan.end(), [&](int a) { return actions.count(a) > 0; });
    };
    CHECK(count_in(observations) == 1);
    CHECK(count_in(moves) == 3);
  }
}

TEST_CASE("a requirement holds if it holds in every world") {
  SUBCASE("a goal that no action can reach") {
    Problem problem({"visible", "hidden"});
    problem.goal = problem.formulas.conjunction({Literal(0, true), Literal(1, true)});
    const State with = state_of(problem, {0, 1}), without = state_of(problem, {0});
    CHECK(shortest_plans(problem, {with, without}).empty());
    CHECK(translate(problem, {with, without}).task().facts == 1);  // "hidden" in the second world
    CHECK(shortest_plans(problem, {with}) == std::vector<Plan>{{}});
  }
  SUBCASE("for a different reason in each") {
    Problem problem({"p", "q", "done"});
    problem.add_action("finish", problem.formulas.disjunction({Literal(0, true), Literal(1, true)}),
                       {{Formula(true), Literal(2, true)}});
    problem.goal = Literal(2, true);
    CHECK(shortest_plans(problem, {state_of(problem, {0}), state_of(problem, {1})}) == std::vector<Plan>{{0}});
    CHECK(shortest_plans(problem, {state_of(problem, {0}), state_of(problem, {})}).empty());
  }
  SUBCASE("after effects that differ") {
    Problem problem({"flag", "out"});
    const Literal flag(0, true), out(1, true);
    problem.add_action("act", Formula(true), {{flag, out}, {~flag, ~out}});
    problem.goal = out;
    CHECK(shortest_plans(problem, {state_of(problem, {0}), state_of(problem, {})}).empty());
    CHECK(shortest_plans(problem, {state_of(problem, {0})}) == std::vector<Plan>{{0}});
    problem.add_action("other", Formula(true), {{~flag, out}});
    CHECK(shortest_plans(problem, {state_of(problem, {0}), state_of(problem, {})}) == std::vector<Plan>{{0, 1}});
  }
}

TEST_CASE("a refuted world never constrains anything again") {
  // "write" makes p false and q true only where o does not hold.
  Problem problem({"o", "p", "q"});
  const Literal o(0, true), p(1, true), q(2, true);
  problem.add_sensing_action("sense", Formula(true), 0);
  problem.add_action("write", Formula(true), {{~o, ~p}, {~o, q}});
  problem.goal = problem.formulas.conjunction({p, ~q});
  problem.add_action("needs p", p, {});
  problem.add_action("needs not q", ~q, {});
  const KnowledgeTranslation translation = translate(problem, {state_of(problem, {0, 1}), state_of(problem, {1})});
  const TaskRunner runner(translation);
  auto facts = runner.after(1, runner.start());
  CHECK(runner.after(2, facts).empty());
  CHECK(runner.after(3, facts).empty());
  for (int action : {0, 1, 1}) {
    facts = runner.after(action, facts);
    if (action == 0) continue;
    CHECK_FALSE(runner.after(2, facts).empty());
    CHECK_FALSE(runner.after(3, facts).empty());
    CHECK(runner.reaches_goal(facts));
  }
}

TEST_CASE("random problems: the plans of the task are those of the definition, with and without shared facts") {
  Rng rng(1);
  int plans = 0, helpers = 0, shared = 0;
  for (int round = 0; round < 300; ++round) {
    const int facts = round % 3 == 0 ? 10 : 4;
    const Literal different(facts, true), never(facts + 1, true);
    Problem problem(std::vector<std::string>(static_cast<std::size_t>(facts) + 2, "f"));
    FormulaPool pool(facts);  // formulas do not use the last two facts
    const auto formula = [&] {
      const Formula f = random_formula(pool, rng, rng.below(4), rng.coin());
      FormulaPool::Memo memo;
      return problem.formulas.substitute(pool, f, [](int fact) { return Literal(fact, true); }, memo);
    };
    for (std::uint64_t a = 0, n = 2 + rng.below(2); a < n; ++a) {
      std::vector<Effect> effects;
      for (std::uint64_t i = 0, m = 1 + rng.below(4); i < m; ++i) {
        effects.push_back({formula(), Literal(static_cast<int>(rng.below(facts)), rng.coin())});
      }
      problem.add_action("change", rng.coin() ? Formula(true) : formula(), effects);
    }
    for (std::uint64_t a = 0, n = rng.below(3); a < n; ++a) {
      problem.add_sensing_action("sense", rng.coin() ? Formula(true) : formula(), static_cast<int>(rng.below(facts)));
    }
    problem.goal = formula();
    const std::size_t changing = problem.actions.size();
    for (int f = 0; f < facts; ++f) {
      for (bool value : {false, true}) problem.add_action("test", Literal(f, value), {});
    }
    States states;
    for (std::uint64_t w = 0, n = 1 + rng.below(4); w < n; ++w) {
      State state = states.empty() ? State(facts + 2) : states.front();
      for (int f = 0; f < facts; ++f) {
        if (states.empty() || rng.below(3) == 0) state.assign({f, rng.coin()});
      }
      state.assign(w == 0 ? different : ~different);
      states.push_back(state);
    }
    const std::size_t growth = round % 2 == 0 ? ConjunctiveForm::kGrowth : 0;
    const Comparison comparison(problem, states, changing, 3, growth);
    plans += comparison.plans();
    helpers += comparison.helpers();

    // An action that is never applicable but writes every fact differently in each world.
    std::vector<Effect> effects;
    effects.reserve(facts);
    for (int f = 0; f < facts; ++f) effects.push_back({different, Literal(f, true)});
    problem.add_action("never", never, effects);
    shared += Comparison(problem, states, changing, 3, growth).facts() - comparison.facts();
  }
  CHECK(plans > 0);
  CHECK(helpers > 0);
  CHECK(shared > 0);
}

TEST_CASE("building a translation can be interrupted at every action") {
  Problem problem({"never"});
  for (int i = 0; i < 100; ++i) problem.add_action("a", Literal(0, true), {});
  int looks = 0;
  Deadline deadline([&] { ++looks; }, Deadline::Clock::duration::zero());
  const ConjunctiveForm form(problem, deadline);
  const State state(1);
  looks = 0;
  const KnowledgeTranslation translation(form, {{state, state}}, deadline);
  CHECK(translation.task().operators.empty());
  CHECK(looks >= 100);
  deadline.start(0.0);
  CHECK_THROWS_AS(KnowledgeTranslation(form, {{state, state}}, deadline), Interrupted);
}
