// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/online_planner.hpp"

#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <new>
#include <string>

#include "core/planning.hpp"
#include "sdr/planning_failure.hpp"
#include "util/errors.hpp"

using namespace cpor;
using Outcome = ClassicalResult::Outcome;

namespace {

/// Two hidden facts; "a" makes one of them true.
std::shared_ptr<Problem> problem() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"p", "q"});
  pr->add_action("a", Formula(true), {{Formula(true), Literal(0, true)}});
  pr->goal = Literal(0, true);
  return pr;
}

}  // namespace

TEST_CASE("a plan is made for a fresh sample and the witnesses, and the sample is kept") {
  Setup setup(problem(), 0, 2);
  Situation situation = start(setup.belief);
  CHECK_FALSE(setup.planner.reaches_goal(situation));
  CHECK(setup.planner.plan(situation) == std::vector<int>{0});
  CHECK(situation.sample.size() == 2);  // and the witness comes on top
  const std::vector<World> sample = situation.sample;
  setup.planner.plan(situation);
  CHECK(situation.sample == sample);
  CHECK(setup.run->metrics.counts.at("goal_witness") == 1);
  CHECK(setup.run->metrics.counts.at("sampling") == 1);
  CHECK(setup.run->metrics.counts.at("classical_planner") == 2);
}

TEST_CASE("every sample prefers the same values") {
  const auto pr = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "r", "s", "t", "u"});
  for (int size : {1, 100}) {  // or as many as there are
    Setup setup(pr, 3, size);
    Situation first = start(setup.belief), second = start(setup.belief);
    setup.planner.plan(first);
    setup.planner.plan(second);
    CHECK(first.sample == second.sample);
  }
}

TEST_CASE("sampling, translation and classical planning are timed one by one") {
  struct Looking : ClassicalPlanner {
    ClassicalResult solve(const ClassicalTask&, Deadline&) override {
      seconds = run->metrics.seconds;
      return {Outcome::Plan, {}, ""};
    }
    std::shared_ptr<Run> run;
    std::map<std::string, double> seconds;
  };
  const auto classical = std::make_shared<Looking>();
  Setup setup(problem(), 0, 1, classical);
  classical->run = setup.run;
  Situation situation = start(setup.belief);
  setup.planner.plan(situation);
  CHECK(classical->seconds.at("sampling") > 0);
  CHECK(classical->seconds.at("translation") > 0);
  CHECK(classical->seconds.at("classical_planner") == 0);
}

TEST_CASE("the time limit ends a translation") {
  const auto classical = std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{});
  Setup setup(problem(), 0, 1, classical);
  Situation situation = start(setup.belief);
  situation.sample = {setup.belief->worlds().front()};
  setup.run->deadline.start(0.0);
  CHECK_THROWS_AS(setup.planner.plan(situation), Interrupted);
  CHECK(classical->calls == 0);
}

TEST_CASE("a check that fails adds the world in which it fails and teaches nothing") {
  const Literal flag(0, true), done(1, true);
  const auto pr = std::make_shared<Problem>(std::vector<std::string>{"flag", "done"});
  pr->initial.known.insert(~done);
  pr->add_action("finish", flag, {{Formula(true), done}});
  pr->add_sensing_action("look", flag, 0);
  pr->add_action("wait", ~done, {});
  pr->goal = done;
  for (int action : {0, 1}) {
    Setup setup(pr);
    Situation situation = start(setup.belief);
    situation.sample = {*situation.belief->world({flag})};
    CHECK(setup.planner.plan(situation) == std::vector<int>{0});
    const LiteralSet known = situation.belief->known();
    CHECK_FALSE(setup.planner.is_safe(situation, action));
    CHECK(setup.planner.is_safe(situation, 2));
    CHECK(setup.run->metrics.counts.at("precondition_witness") == 1);
    CHECK(situation.belief->known() == known);
    CHECK_FALSE(situation.knows_value(*pr, 0));
    REQUIRE(situation.witnesses.size() == 1);
    CHECK_FALSE(situation.witnesses.front().current[0]);
    CHECK_THROWS_AS(setup.planner.plan(situation), PlanningFailure);  // no plan works in both worlds
  }
}

TEST_CASE("an answer that is not a plan becomes the exception that says so") {
  const auto plan_with = [](Outcome outcome) {
    Setup setup(problem(), 0, 2, std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{outcome, {}, "why"}}));
    Situation situation = start(setup.belief);
    setup.planner.plan(situation);
  };
  CHECK_THROWS_WITH_AS(plan_with(Outcome::Interrupted), "why", Interrupted);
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
