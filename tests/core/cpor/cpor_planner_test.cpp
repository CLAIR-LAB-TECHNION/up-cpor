// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/cpor_planner.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <string>

#include "core/planning.hpp"
#include "oracles/belief_space.hpp"
#include "oracles/random_problems.hpp"
#include "sdr/planning_failure.hpp"
#include "util/errors.hpp"

using namespace cpor;

namespace {

const Formula always(true);

/// Three doors, one of them open: walking through an open door reaches the goal.
std::shared_ptr<Problem> doors() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"open a", "open b", "open c", "through"});
  const Literal a(0, true), b(1, true), c(2, true), through(3, true);
  pr->initial.known.insert(~through);
  pr->initial.oneofs = {{a, b, c}};
  pr->goal = through;
  for (int door = 0; door < 3; ++door) pr->add_sensing_action("try " + std::to_string(door), always, door);
  for (Literal door : {a, b, c}) pr->add_action("walk", door, {{always, through}});
  return pr;
}

/// Plans offline and checks the result against the exact belief space. False if there is no plan.
bool check(const std::shared_ptr<Problem>& problem, const BeliefSpace& space, const Setup& setup,
           CporPlanner::Options options) {
  CporPlanner planner(setup.planner, setup.belief, options);
  try {
    planner.solve();
  } catch (const PlanningFailure& failure) {
    REQUIRE(failure.outcome == ClassicalResult::Outcome::Exhausted);
    REQUIRE_FALSE(space.dead_end_free);
    return false;
  }
  REQUIRE(first_flaw(*problem, planner.graph()) == "");
  REQUIRE(space.solvable);
  return true;
}

PlanGraph solve(const Setup& setup, CporPlanner::Options options = {}) {
  CporPlanner planner(setup.planner, setup.belief, options);
  planner.solve();
  return planner.graph();
}

}  // namespace

TEST_CASE("a problem whose goal holds initially has an empty plan") {
  const auto pr = doors();
  pr->goal = Literal(3, false);
  const Setup setup(pr);
  const PlanGraph graph = solve(setup);
  CHECK(graph.root == PlanGraph::kGoal);
  CHECK(graph.nodes.empty());
  CHECK(setup.run->metrics.counts.count("classical_planner") == 0);
}

TEST_CASE("a plan restores what an observation has used up before the next one") {
  // Scanning a site needs a charge. What there is at the two sites is unrelated, and each has to be dealt with.
  const Literal charged(0, true);
  auto pr = std::make_shared<Problem>(
      std::vector<std::string>{"charged", "ready 1", "ready 2", "gold 1", "gold 2", "done 1", "done 2"});
  for (Literal l : {charged, Literal(1, false), Literal(2, false), Literal(5, false), Literal(6, false)}) {
    pr->initial.known.insert(l);
  }
  pr->goal = pr->formulas.conjunction({Literal(5, true), Literal(6, true)});
  pr->add_action("recharge", ~charged, {{always, charged}});
  for (int site = 1; site <= 2; ++site) {
    const Literal ready(site, true), gold(2 + site, true), done(4 + site, true);
    pr->add_action("power", charged, {{always, ready}, {always, ~charged}});
    pr->add_sensing_action("scan", ready, gold.fact());
    pr->add_action("take", gold, {{always, done}});
    pr->add_action("skip", ~gold, {{always, done}});
  }
  for (bool reuse : {false, true}) {
    const Setup setup(pr);
    CHECK(first_flaw(*pr, solve(setup, {false, reuse})) == "");
  }
}

TEST_CASE("a sensing action whose outcome is known is left out") {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"open", "through"});
  pr->initial.known.insert(Literal(1, false));
  pr->goal = Literal(1, true);
  pr->add_sensing_action("try", always, 0);
  pr->add_action("jump", always, {{always, Literal(1, true)}});
  using Outcome = ClassicalResult::Outcome;
  const Setup setup(pr, 0, 2,
                    std::make_shared<ScriptedPlanner>(
                        std::vector<ClassicalResult>{{Outcome::Plan, {0, 0, 1}, ""}, {Outcome::Plan, {0, 1}, ""}}));
  const PlanGraph graph = solve(setup, {true, false});
  CHECK(first_flaw(*pr, graph) == "");
  CHECK(graph.nodes.size() == 3);  // "try" once, and "jump" after each of its outcomes
}

TEST_CASE("a sensing action branches") {
  for (bool continue_plan : {false, true}) {
    for (std::uint64_t seed = 0; seed < 10; ++seed) {
      const Setup setup(doors(), seed);
      const PlanGraph graph = solve(setup, {continue_plan, false});
      CHECK(first_flaw(*setup.problem, graph) == "");
      CHECK(graph.nodes.size() == 5);  // two doors to try, three ways to walk
    }
  }
}

TEST_CASE("a failure and a stop leave the part of the graph that was built") {
  const auto pr = doors();
  pr->actions.pop_back();  // no way through the last door
  const Setup setup(pr);
  CporPlanner planner(setup.planner, setup.belief, {});
  CHECK_THROWS_AS(planner.solve(), PlanningFailure);

  using Outcome = ClassicalResult::Outcome;
  const Setup scripted(doors(), 0, 2,
                       std::make_shared<ScriptedPlanner>(
                           std::vector<ClassicalResult>{{Outcome::Plan, {0}, ""}, {Outcome::CutOff, {}, "too large"}}));
  CporPlanner stopped(scripted.planner, scripted.belief, {});
  CHECK_THROWS_WITH_AS(stopped.solve(), "after node 0 (try 0): too large", PlanningFailure);
  REQUIRE(stopped.graph().nodes.size() == 1);
  CHECK(stopped.graph().root == 0);
  CHECK(stopped.graph().nodes[0].next[0] == PlanGraph::kOpen);
}

TEST_CASE("the deadline stops the construction") {
  const Setup setup(doors());
  setup.run->deadline.start(0.0);
  CHECK_THROWS_AS(solve(setup), Interrupted);
}

TEST_CASE("random problems: the plan is valid, and there is one where there are no dead ends") {
  Rng rng(11);
  int solved = 0, conformant = 0;
  for (int round = 0; round < 800; ++round) {
    RandomProblemOptions options;
    options.formula_depth = round % 3;
    options.sensing_actions = round / 2 % 5;
    options.facts = 5 + round % 2;
    options.hidden = 2 + round % 3;
    const auto pr = random_problem(options, rng);
    const BeliefSpace space = explore_beliefs(*pr);
    if (check(pr, space, Setup(pr, round, 1 + round % 3), {round % 2 == 0, true})) {
      ++solved;
      conformant += options.sensing_actions == 0;
    }
  }
  CHECK(solved > 200);
  CHECK(conformant > 20);
}

TEST_CASE("random corridors: plans that branch and reuse their parts are valid") {
  Rng rng(17);
  int solved = 0, reused = 0;
  for (int round = 0; round < 1000; ++round) {
    const auto pr = random_corridor(1 + round % 3, 3 + round % 3, rng);
    const BeliefSpace space = explore_beliefs(*pr);
    for (bool continue_plan : {false, true}) {
      for (bool reuse : {false, true}) {
        const Setup setup(pr, round, 1 + round % 3);
        solved += check(pr, space, setup, {continue_plan, reuse});
        reused += setup.run->metrics.counts.count("reuse") > 0;
      }
    }
  }
  CHECK(solved > 500);
  CHECK(reused > 100);
}

TEST_CASE("without an informative observation, a branch replans at most once for every initial world") {
  Rng rng(13);
  for (int round = 0; round < 200; ++round) {
    RandomProblemOptions options;
    options.sensing_actions = 0;
    options.hidden = 4;
    const Setup setup(random_problem(options, rng), round, 1);
    try {
      solve(setup);
    } catch (const PlanningFailure&) {
      continue;
    }
    const auto& counts = setup.run->metrics.counts;
    const auto count = [&](const char* name) { return counts.count(name) ? counts.at(name) : 0; };
    REQUIRE(count("precondition_witness") + count("goal_witness") <
            static_cast<std::int64_t>(setup.belief->worlds().size()));
  }
}
