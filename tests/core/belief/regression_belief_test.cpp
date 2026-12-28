// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/regression_belief.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <functional>
#include <new>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "core/allocations.hpp"
#include "core/small_stack.hpp"
#include "model/transition.hpp"
#include "oracles/checked_belief.hpp"
#include "oracles/explicit_belief.hpp"
#include "oracles/random_problems.hpp"
#include "util/errors.hpp"

using namespace cpor;

namespace {

Formula conjunction(Problem& problem, const std::vector<Formula>& parts) { return problem.formulas.conjunction(parts); }

/// Three rooms, and an action that shows which of them the robot may be in.
struct Rooms {
  static constexpr int kOk = 0, kAt1 = 1, kAt2 = 2, kAt3 = 3, kFreeA = 4, kFreeB = 5;
  const Literal ok{kOk, true}, at1{kAt1, true}, at2{kAt2, true}, at3{kAt3, true}, free_a{kFreeA, true},
      free_b{kFreeB, true};
  static constexpr int kCheck = 0, kSense = 1;

  Rooms() {
    problem->initial.oneofs.push_back({at1, at2, at3});
    problem->initial.known.insert(~ok);
    std::vector<Effect> effects{{Formula(true), ok}};
    for (Literal room : {at1, at2, at3}) {
      const Formula first_check = conjunction(*problem, {~ok, room});
      const bool a_is_free = room != at3;
      effects.push_back({first_check, Literal(kFreeA, a_is_free)});
      effects.push_back({first_check, Literal(kFreeB, !a_is_free)});
    }
    problem->add_action("check", Formula(true), effects);
    problem->add_sensing_action("sense", Formula(true), kFreeA);
  }

  std::shared_ptr<Problem> problem =
      std::make_shared<Problem>(std::vector<std::string>{"ok", "at-1", "at-2", "at-3", "free-a", "free-b"});
};

Belief::Ptr regression_belief(const std::shared_ptr<const Problem>& problem,
                              const std::shared_ptr<Run>& run = std::make_shared<Run>()) {
  return std::make_shared<RegressionBelief>(problem, run);
}

}  // namespace

TEST_CASE("an observation settles what was true in the past") {
  const Rooms rooms;
  const Belief::Ptr checked = regression_belief(rooms.problem)->apply(Rooms::kCheck);
  CHECK(checked->known().contains(rooms.ok));
  CHECK_FALSE(checked->entails(rooms.free_a));
  CHECK_FALSE(checked->entails(~rooms.at3));

  const Belief::Ptr is_free = checked->apply(Rooms::kSense)->observe(rooms.free_a);
  CHECK(is_free->known().contains(rooms.free_a));
  CHECK(is_free->entails(~rooms.at3));
  CHECK(is_free->entails(~rooms.free_b));
  CHECK_FALSE(is_free->entails(rooms.at1));
  CHECK_FALSE(is_free->entails(~rooms.at1));

  State in_room_2(6);
  in_room_2.assign(rooms.at2);
  State seen = in_room_2;
  seen.assign(rooms.ok);
  seen.assign(rooms.free_a);
  CHECK(is_free->world({rooms.at3, ~rooms.at1}) == World{in_room_2, seen});  // room 3 is impossible

  // Nothing of that reaches the other branch, where unit propagation finds the room.
  const Belief::Ptr is_not_free = checked->observe(~rooms.free_a);
  CHECK(is_not_free->known().contains(rooms.at3));
  CHECK(is_not_free->known().contains(rooms.free_b));
  CHECK_FALSE(checked->entails(~rooms.at3));
}

TEST_CASE("constraints speak about the initial state only") {
  // The robot is at one of three places, an item is in x or in y, and where there is a wall it is safe.
  auto problem = std::make_shared<Problem>(
      std::vector<std::string>{"at-1", "at-2", "at-3", "in-x", "in-y", "elsewhere", "wall", "safe"});
  const Literal at1(0, true), at2(1, true), at3(2, true), in_x(3, true), in_y(4, true), elsewhere(5, true),
      wall(6, true), safe(7, true);
  problem->initial.oneofs = {{at1, at2, at3}, {in_x, in_y}};
  problem->initial.constraints.push_back(problem->formulas.disjunction({~wall, safe}));
  problem->initial.known.insert(~elsewhere);
  problem->add_action("move", Formula(true), {{at1, ~at1}, {at1, at2}, {at2, ~at2}, {at2, at3}});
  problem->add_action("take", in_x, {{Formula(true), ~in_x}, {Formula(true), elsewhere}});
  problem->add_action("build", Formula(true), {{Formula(true), wall}});
  const int move = 0, take = 1, build = 2;
  const Formula right_of_1 = problem->formulas.disjunction({at2, at3});
  const Formula not_both = ~conjunction(*problem, {at2, at3});
  const Belief::Ptr root = regression_belief(problem);

  CHECK(root->observe(~at1)->observe(~at2)->known().contains(at3));
  CHECK(root->observe(at3)->known().contains(~at1));
  CHECK(root->observe(in_x)->known().contains(~in_y));
  CHECK(root->observe(wall)->known().contains(safe));

  const Belief::Ptr taken = root->observe(in_x)->apply(take);
  CHECK(taken->consistent());
  CHECK(taken->entails(~in_x));
  CHECK(taken->entails(~in_y));
  CHECK(taken->entails(elsewhere));

  const Belief::Ptr built = root->apply(build);
  CHECK(built->known().contains(wall));
  CHECK_FALSE(built->entails(safe));

  const Belief::Ptr moved = root->observe(~at3)->apply(move);
  CHECK(moved->entails(right_of_1));
  CHECK(moved->entails(not_both));
  CHECK_FALSE(moved->entails(~at2));
  CHECK_FALSE(moved->entails(~at3));
}

TEST_CASE("an observation of an effect speaks about its condition") {
  auto problem = std::make_shared<Problem>(std::vector<std::string>{"f", "c", "d"});
  const Literal f(0, true), c(1, true), d(2, true);
  problem->initial.known.insert(~f);
  const Formula c_and_d = conjunction(*problem, {c, d});
  problem->add_action("if c", Formula(true), {{c, f}});
  problem->add_action("if c and not d", Formula(true), {{conjunction(*problem, {c, ~d}), f}});
  problem->add_action("if c and d", Formula(true), {{c_and_d, f}});
  problem->add_action("copy d to c", Formula(true), {{d, c}, {~d, ~c}});
  const int if_c = 0, if_c_and_not_d = 1, if_c_and_d = 2, copy_d_to_c = 3;
  const Belief::Ptr root = regression_belief(problem);

  const LiteralSet fired = root->apply(if_c_and_not_d)->observe(f)->known();
  CHECK(fired.contains(c));
  CHECK(fired.contains(~d));
  CHECK(root->apply(if_c)->observe(~f)->known().contains(~c));

  const Belief::Ptr one_is_false = root->apply(if_c_and_d)->observe(~f);
  CHECK_FALSE(one_is_false->entails(~c));
  CHECK_FALSE(one_is_false->entails(~d));
  CHECK(one_is_false->entails(~c_and_d));

  const Belief::Ptr c_was_true = root->apply(if_c)->apply(copy_d_to_c)->observe(f);
  CHECK_FALSE(c_was_true->entails(c));
  CHECK_FALSE(c_was_true->entails(~c));

  CHECK(root->observe(c)->apply(if_c)->known().contains(f));
  CHECK(root->apply(if_c)->observe(c)->known().contains(f));
  CHECK(root->apply(copy_d_to_c)->observe(d)->known().contains(c));
}

TEST_CASE("an action that adds and deletes a fact") {
  auto problem = std::make_shared<Problem>(std::vector<std::string>{"p", "c"});
  const Literal p(0, true), c(1, true);
  problem->add_action("a", Formula(true), {{c, p}, {Formula(true), ~p}});
  const Belief::Ptr after = regression_belief(problem)->apply(0);
  CHECK_FALSE(after->known().contains(~p));
  CHECK_FALSE(after->entails(~p));
  CHECK(after->entails(p, {c}));
  CHECK(after->entails(~p, {~c}));
  CHECK(after->observe(p)->known().contains(c));
  CHECK(after->observe(~p)->known().contains(~c));
}

TEST_CASE("an observed literal is known, also if it held already without being recorded") {
  // q becomes true where a and b hold, and where a holds and b does not. So it does once a is observed.
  auto problem = std::make_shared<Problem>(std::vector<std::string>{"a", "b", "both", "only a", "q"});
  const Literal a(0, true), b(1, true), both(2, true), only_a(3, true), q(4, true);
  for (Literal l : {~both, ~only_a, ~q}) problem->initial.known.insert(l);
  problem->add_action("look", Formula(true),
                      {{conjunction(*problem, {a, b}), both}, {conjunction(*problem, {a, ~b}), only_a}});
  problem->add_action("conclude", Formula(true), {{both, q}, {only_a, q}});
  const Belief::Ptr belief = regression_belief(problem)->apply(0)->observe(a)->apply(1);
  REQUIRE_FALSE(belief->known().contains(q));  // or there is nothing to test here
  CHECK(belief->observe(q)->known().contains(q));
}

TEST_CASE("contradictory assumptions and observations") {
  const Rooms rooms;
  const Belief::Ptr root = regression_belief(rooms.problem);
  CHECK(root->entails(rooms.ok, {rooms.at1, ~rooms.at1}));
  CHECK(root->entails(rooms.ok, {rooms.at1, rooms.at2}));
  CHECK(root->entails(rooms.ok, {rooms.ok}));
  CHECK(root->consistent());
  CHECK_FALSE(root->known().contains(rooms.ok));
  CHECK_FALSE(root->entails(rooms.ok));

  for (const Belief::Ptr& nothing : {root->observe(rooms.at1)->observe(rooms.at2), root->observe(rooms.ok)}) {
    CHECK_FALSE(nothing->consistent());
    CHECK(nothing->entails(Formula(false)));
    CHECK_FALSE(nothing->world({}).has_value());
    CHECK_FALSE(nothing->witness(Formula(false)).has_value());
  }
}

TEST_CASE("known literals include what a query proved without assumptions") {
  Rooms rooms;
  const Formula not_3_and_not_b = conjunction(*rooms.problem, {~rooms.at3, ~rooms.free_b});
  const auto belief_after = [&] {
    return regression_belief(rooms.problem)->apply(Rooms::kCheck)->observe(rooms.free_a);
  };
  const Belief::Ptr belief = belief_after();
  const LiteralSet before = belief->known();
  CHECK_FALSE(before.contains(~rooms.at3));
  CHECK(belief->entails(~rooms.at3, {~rooms.at1}));
  CHECK(belief->entails(rooms.at2, {~rooms.at1}));
  CHECK(belief->known() == before);
  CHECK(belief->entails(not_3_and_not_b));
  CHECK(belief->known().contains(~rooms.at3));
  CHECK(belief->known().contains(~rooms.free_b));
  CHECK(belief->apply(Rooms::kSense)->known().contains(~rooms.at3));
  CHECK_FALSE(belief->witness(rooms.ok).has_value());

  const Belief::Ptr other = belief_after();
  CHECK(other->witness(rooms.at2).has_value());
  CHECK(other->known() == before);
  CHECK_FALSE(other->witness(not_3_and_not_b).has_value());
  CHECK(other->known() == belief->known());
}

TEST_CASE("queries are counted, timed and traced") {
  const Rooms rooms;
  using Names = std::vector<std::string>;
  using Query = std::tuple<std::string, std::string, Names, bool>;  // its name, formula, literals and answer
  std::vector<Query> queries;
  const auto run =
      std::make_shared<Run>(0, Trace(TraceLevel::Queries, [&](const TraceEvent& event) {
                              CHECK(event.level == TraceLevel::Queries);
                              const auto& values = event.values;
                              queries.emplace_back(event.name, std::get<std::string>(values[0].second),
                                                   std::get<Names>(values[1].second), std::get<bool>(values[2].second));
                            }));
  const Belief::Ptr belief = regression_belief(rooms.problem, run);
  belief->apply(Rooms::kCheck);
  const Belief::Ptr observed = belief->observe(rooms.at1);
  CHECK(run->metrics.counts.at("belief") == 2);
  CHECK(run->metrics.counts.count("sat") == 0);  // unit propagation is no search
  belief->entails(rooms.at1, {rooms.at2});
  CHECK(run->metrics.counts.at("sat") == 1);
  belief->consistent();
  belief->world({rooms.at3, ~rooms.ok});
  belief->witness(rooms.at1);
  observed->witness(rooms.at1);
  CHECK(run->metrics.counts.at("belief") == 7);
  const Belief::Ptr nothing = belief->observe(rooms.ok);
  nothing->consistent();
  nothing->world({});
  CHECK(queries == std::vector<Query>{{"entails", "at-1", {"at-2"}, false},
                                      {"consistent", "true", {}, true},
                                      {"world", "true", {"at-3", "not ok"}, true},
                                      {"witness", "at-1", {}, true},
                                      {"witness", "at-1", {}, false},
                                      {"consistent", "true", {}, false},
                                      {"world", "true", {}, false}});
}

TEST_CASE("no call begins after the deadline, not even one that needs no search") {
  const Rooms rooms;
  const auto run = std::make_shared<Run>();
  const Belief::Ptr belief = regression_belief(rooms.problem, run);
  CHECK(belief->consistent());
  run->deadline.start(0.0);
  CHECK_THROWS_AS(belief->consistent(), Interrupted);
  CHECK_THROWS_AS(belief->entails(~rooms.ok), Interrupted);
  CHECK_THROWS_AS(belief->apply(Rooms::kCheck), Interrupted);
  CHECK_THROWS_AS(belief->observe(rooms.at1), Interrupted);
  CHECK_THROWS_AS(belief->world({}), Interrupted);
  CHECK_THROWS_AS(belief->witness(~rooms.ok), Interrupted);
}

TEST_CASE("what is known needs no search") {
  Rooms rooms;
  const auto run = std::make_shared<Run>();
  const Belief::Ptr checked = regression_belief(rooms.problem, run)->apply(Rooms::kCheck);
  CHECK(checked->entails(rooms.ok));
  CHECK_FALSE(checked->witness(rooms.ok).has_value());
  CHECK(checked->observe(rooms.ok)->known() == checked->known());
  CHECK(run->metrics.counts.count("sat") == 0);
  CHECK(run->metrics.counts.at("sat_load") == 1);  // by the first belief

  rooms.problem->initial.constraints.emplace_back(rooms.at3);
  CHECK(regression_belief(rooms.problem)->known().contains(~rooms.at1));
}

namespace {

/// Asks every kind of question about the beliefs of a random tree of histories. `attempt` makes each call.
template <class Attempt>
void explore(const Problem& problem, const std::vector<Formula>& formulas, const Belief::Ptr& root, int steps, Rng& rng,
             Attempt&& attempt) {
  const auto literal = [&] { return Literal{static_cast<int>(rng.below(problem.facts())), rng.coin()}; };
  const auto literals = [&](std::uint64_t at_most) {
    std::vector<Literal> result;
    for (std::uint64_t i = rng.below(at_most + 1); i > 0; --i) result.push_back(literal());
    return result;
  };
  std::vector<Belief::Ptr> beliefs{root};
  for (int step = 0; step < steps; ++step) {
    const Belief::Ptr belief = rng.coin() ? beliefs.back() : beliefs[rng.below(beliefs.size())];
    const Formula f = rng.coin() ? Formula(literal()) : formulas[rng.below(formulas.size())];
    const std::vector<Literal> few = literals(2);
    const std::vector<Literal> preferences = literals(6);
    attempt(*belief, [&] { return belief->entails(f, few); });
    attempt(*belief, [&] { return belief->consistent(); });
    attempt(*belief, [&] { return belief->witness(f).has_value(); });
    std::vector<State> found;
    for (std::uint64_t worlds = rng.below(4); worlds > 0; --worlds) {
      const auto world = attempt(*belief, [&] { return belief->world(preferences, found); });
      if (!world) break;
      found.push_back(world->initial);
    }
    attempt(*belief, [&] { return belief->entails(f); });
    belief->known();

    const int action = static_cast<int>(rng.below(problem.actions.size()));
    const Action& a = problem.actions[action];
    if (rng.below(8) == 0) {
      const Literal seen = literal();
      beliefs.push_back(attempt(*belief, [&] { return belief->observe(seen); }));
    } else if (attempt(*belief, [&] { return belief->entails(a.precondition); })) {
      Belief::Ptr next = attempt(*belief, [&] { return belief->apply(action); });
      if (a.observed) {
        const Literal seen(*a.observed, rng.coin());
        next = attempt(*next, [&] { return next->observe(seen); });
      }
      beliefs.push_back(next);
    }
  }
}

RandomProblemOptions random_options(Rng& rng) {
  RandomProblemOptions options;
  options.facts = 4 + static_cast<int>(rng.below(5));
  options.hidden = 2 + static_cast<int>(rng.below(options.facts - 1));
  options.oneofs = static_cast<int>(rng.below(3));
  options.long_oneof = rng.coin();
  options.disjunctions = static_cast<int>(rng.below(3));
  options.actions = 4;
  options.formula_depth = static_cast<int>(rng.below(3));
  return options;
}

std::vector<Formula> random_formulas(Problem& problem, Rng& rng) {
  std::vector<Formula> formulas{problem.goal, Formula(true), Formula(false)};
  for (int i = 0; i < 6; ++i) formulas.push_back(random_formula(problem.formulas, 2, rng));
  return formulas;
}

Belief::Ptr checked_belief(const std::shared_ptr<Problem>& problem,
                           const std::shared_ptr<Run>& run = std::make_shared<Run>()) {
  return std::make_shared<CheckedBelief>(problem, regression_belief(problem, run),
                                         std::make_shared<ExplicitBelief>(problem, 256, std::make_shared<Run>()));
}

}  // namespace

TEST_CASE("random histories: every answer agrees with the enumeration of all worlds") {
  Rng rng(1);
  for (int round = 0; round < 2000; ++round) {
    const std::shared_ptr<Problem> problem = random_problem(random_options(rng), rng);
    const std::vector<Formula> formulas = random_formulas(*problem, rng);
    explore(*problem, formulas, checked_belief(problem), 20, rng,
            [](const Belief&, const auto& query) { return query(); });
  }
}

TEST_CASE("an interrupted query can be repeated and changes nothing") {
  Rng rng(2);
  int checks_left = 0;
  const auto run = std::make_shared<Run>(0, Trace(),
                                         Deadline(
                                             [&] {
                                               if (--checks_left == 0) throw Interrupted("stop");
                                             },
                                             std::chrono::milliseconds(0)));
  int interruptions = 0;
  for (int round = 0; round < 300; ++round) {
    const std::shared_ptr<Problem> problem = random_problem(random_options(rng), rng);
    const std::vector<Formula> formulas = random_formulas(*problem, rng);
    explore(*problem, formulas, checked_belief(problem, run), 20, rng, [&](const Belief& belief, const auto& query) {
      const LiteralSet known = belief.known();
      for (int checks = 1;; ++checks) {  // stops at the first check of the deadline, then at the second, and so on
        checks_left = checks;
        try {
          return query();
        } catch (const Interrupted&) {
          ++interruptions;
          REQUIRE(belief.known() == known);
        }
      }
    });
  }
  CHECK(interruptions > 10000);
}

TEST_CASE("a query that runs out of memory can be repeated") {
  Rng rng(3);
  int failures = 0;
  for (int round = 0; round < 20; ++round) {
    const std::shared_ptr<Problem> problem = random_problem(random_options(rng), rng);
    const std::vector<Formula> formulas = random_formulas(*problem, rng);
    explore(*problem, formulas, checked_belief(problem), 20, rng, [&](const Belief&, const auto& query) {
      for (int allocations = 1;; ++allocations) {  // the first allocation fails, then the second, and so on
        try {
          allocations_left = allocations;
          auto answer = query();
          allocations_left = 0;
          return answer;
        } catch (const std::bad_alloc&) {
          ++failures;
        }
      }
    });
  }
  CHECK(failures > 10000);
}

TEST_CASE("an action that ran out of memory leaves nothing behind for the next one") {
  // The first action makes p depend on a and b, the second one on c and d.
  auto problem = std::make_shared<Problem>(std::vector<std::string>{"a", "b", "c", "d", "p"});
  const Literal a(0, true), b(1, true), c(2, true), d(3, true), p(4, true);
  problem->add_action("a and b", Formula(true), {{conjunction(*problem, {a, b}), p}});
  problem->add_action("c and d", Formula(true), {{conjunction(*problem, {c, d}), p}});
  int failures = 0;
  for (bool failed = true; failed;) {  // the first allocation fails, then the second, and so on
    const Belief::Ptr belief = regression_belief(problem);
    allocations_left = failures + 1;
    try {
      belief->apply(0);
      failed = false;
    } catch (const std::bad_alloc&) {
      ++failures;
    }
    allocations_left = 0;
    const Belief::Ptr next = belief->apply(1);
    CHECK(next->entails(p, {c, d}));
    CHECK_FALSE(next->entails(p, {a, b}));
  }
  CHECK(failures > 5);
}

namespace {

/// Three hidden facts. An action changes x if y holds, or y if x holds, and p becomes true if x was true. So the
/// formula of p gets a new part with every step.
struct Accumulation {
  const Literal x{0, true}, y{1, true}, p{2, true};
  static constexpr int kChangeX = 0, kChangeY = 1;

  Accumulation() {
    for (const auto& [changed, if_holds] : {std::pair(x, y), std::pair(y, x)}) {
      problem->add_action("change", Formula(true),
                          {{conjunction(*problem, {if_holds, ~changed}), changed},
                           {conjunction(*problem, {if_holds, changed}), ~changed},
                           {x, p}});
    }
  }

  std::shared_ptr<Problem> problem = std::make_shared<Problem>(std::vector<std::string>{"x", "y", "p"});
};

}  // namespace

TEST_CASE("a fact whose formula gets longer with every step") {
  const Accumulation a;
  Rng rng(4);
  Belief::Ptr belief = checked_belief(a.problem);  // compares every answer
  std::vector<Belief::Ptr> some;                   // while the formulas of the others are dropped
  for (int step = 0; step < 100; ++step) {
    belief = belief->apply(rng.coin() ? Accumulation::kChangeX : Accumulation::kChangeY);
    if (step % 10 == 0) some.push_back(belief);
    CHECK_FALSE(belief->entails(a.p));
    belief->entails(a.p, {a.x});
    belief->entails(a.p, {a.y});
    belief->world({a.y});
    belief->observe(~a.p)->world({a.x, a.y});
  }
  for (const Belief::Ptr& earlier : some) {
    CHECK_FALSE(earlier->entails(a.p));
    earlier->entails(a.p, {a.x});
    earlier->world({a.y});
  }
}

TEST_CASE("memory is linear in the number of steps") {
  const Accumulation a;
  constexpr int kSteps = 4000;
  const std::size_t before = allocated_bytes;
  std::vector<Belief::Ptr> beliefs{regression_belief(a.problem)};
  for (int step = 0; step < kSteps; ++step) beliefs.push_back(beliefs.back()->apply(Accumulation::kChangeX));
  CHECK((allocated_bytes - before) / kSteps < 1000);
}

TEST_CASE("beliefs that were destroyed leave nothing behind") {
  const auto expect_little = [](const std::shared_ptr<Problem>& problem, const auto& use) {
    const Belief::Ptr root = regression_belief(problem);
    const std::size_t before = allocated_bytes;
    use(root);
    CHECK(allocated_bytes - before < 100 * 1000);
  };
  expect_little(Accumulation().problem, [](const Belief::Ptr& root) {
    Rng rng(5);
    for (int history = 0; history < 200; ++history) {
      Belief::Ptr belief = root;
      for (int step = 0; step < 100; ++step) belief = belief->apply(static_cast<int>(rng.below(2)));
    }
  });
  expect_little(Accumulation().problem, [](const Belief::Ptr& root) {  // never two at the same time
    for (int i = 0; i < 5000; ++i) root->apply(i % 2);
  });

  // Every belief adds one formula: the last fact and those that the actions so far have named.
  constexpr int kActions = 12;
  const auto naming = std::make_shared<Problem>(std::vector<std::string>(kActions + 1, "p"));
  for (int fact = 0; fact < kActions; ++fact) {
    naming->add_action("delete the last if not", Formula(true), {{Literal(fact, false), Literal(kActions, false)}});
  }
  const std::function<void(const Belief::Ptr&, int)> apply_all = [&](const Belief::Ptr& belief, int from) {
    for (int action = from; action < kActions; ++action) apply_all(belief->apply(action), action + 1);
  };
  expect_little(naming, [&](const Belief::Ptr& root) { apply_all(root, 0); });

  // No belief adds one.
  const auto swapping = std::make_shared<Problem>(std::vector<std::string>{"x", "y"});
  const Literal x(0, true), y(1, true);
  swapping->add_action("swap", Formula(true), {{Formula(true), ~x}, {Formula(true), ~y}, {x, y}, {y, x}});
  expect_little(swapping, [](const Belief::Ptr& root) {
    Belief::Ptr belief = root;
    for (int step = 0; step < 5000; ++step) belief = belief->apply(0);
  });
}

TEST_CASE("queries leave no formulas behind") {
  constexpr int kFacts = 12;
  const auto problem = std::make_shared<Problem>(std::vector<std::string>(kFacts, "p"));
  const Belief::Ptr belief = regression_belief(problem);
  const std::size_t before = allocated_bytes;
  for (unsigned bits = 0; bits < (1u << kFacts); ++bits) {
    std::vector<Literal> assuming;
    for (int fact = 1; fact < kFacts; ++fact) assuming.emplace_back(fact, ((bits >> fact) & 1) != 0);
    CHECK_FALSE(belief->entails(Literal(0, bits % 2 == 0), assuming));
  }
  CHECK(allocated_bytes < before + 100000);
}

TEST_CASE("a history of 20,000 steps on a small stack") {
  const Accumulation a;
  on_small_stack(256, [&] {
    Belief::Ptr belief = regression_belief(a.problem);
    for (int step = 0; step < 20000; ++step) belief = belief->apply(Accumulation::kChangeX);
    CHECK_FALSE(belief->entails(a.x));
    CHECK_FALSE(belief->entails(a.x, {~a.y}));
    CHECK(belief->entails(a.p, {a.x}));
    CHECK_FALSE(belief->witness(a.x)->current[0]);
    CHECK(belief->observe(a.x)->world({a.y})->initial.satisfies(a.x));
  });
}
