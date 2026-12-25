// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/online_planner.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <new>

#include "core/planning.hpp"
#include "sdr/planning_failure.hpp"
#include "util/errors.hpp"

using namespace cpor;
using Outcome = ClassicalResult::Outcome;

namespace {

/// One hidden fact; "a" makes it true.
std::shared_ptr<Problem> problem() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"p"});
  pr->add_action("a", Formula(true), {{Formula(true), Literal(0, true)}});
  pr->goal = Literal(0, true);
  return pr;
}

}  // namespace

TEST_CASE("a plan is made for a fresh sample and the witnesses, and the sample is kept") {
  Setup setup(problem(), 0, 1);
  Situation situation = start(setup.belief);
  CHECK_FALSE(setup.planner.reaches_goal(situation));
  CHECK(setup.planner.plan(situation) == std::vector<int>{0});
  REQUIRE(situation.sample.size() == 1);
  const World s_prime = situation.sample.front();
  setup.planner.plan(situation);
  CHECK(situation.sample == std::vector<World>{s_prime});
  CHECK(setup.run->metrics.counts.at("goal_witness") == 1);
  CHECK(setup.run->metrics.counts.at("sampling") == 1);
  CHECK(setup.run->metrics.counts.at("classical_planner") == 2);
}

TEST_CASE("an answer that is not a plan becomes the exception that says so") {
  const auto plan_with = [](Outcome outcome) {
    Setup setup(problem(), 0, 2, std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{outcome, {}, "why"}}));
    Situation situation = start(setup.belief);
    setup.planner.plan(situation);
  };
  CHECK_THROWS_AS(plan_with(Outcome::Interrupted), Interrupted);
  CHECK_THROWS_AS(plan_with(Outcome::OutOfMemory), std::bad_alloc);
  for (Outcome outcome : {Outcome::Exhausted, Outcome::Unsupported, Outcome::CutOff, Outcome::InternalError}) {
    try {
      plan_with(outcome);
      FAIL("no exception");
    } catch (const PlanningFailure& failure) {
      CHECK(failure.outcome == outcome);
      CHECK(std::string(failure.what()) == "why");
    }
  }
}

TEST_CASE("a problem without an initial state is not planned for") {
  const auto pr = problem();
  pr->initial.constraints = {Literal(0, true), Literal(0, false)};
  Setup setup(pr);
  CHECK_THROWS_AS(start(setup.belief), UnsupportedProblem);
}
