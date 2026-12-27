// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/sdr_session.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "core/allocations.hpp"
#include "core/planning.hpp"
#include "model/transition.hpp"
#include "oracles/belief_space.hpp"
#include "oracles/random_problems.hpp"
#include "sdr/planning_failure.hpp"
#include "util/errors.hpp"

using namespace cpor;

namespace {

const Literal p(0, true), q(1, true), r(2, true), done(3, true);
const Formula always(true);

std::shared_ptr<Problem> empty_problem() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "r", "done"});
  pr->initial.known.insert(~done);
  pr->goal = done;
  return pr;
}

struct Execution {
  std::vector<int> actions;
  State final;
};

/// Plays the environment whose initial state is `state`.
Execution execute(const Problem& problem, SdrSession& session, State state) {
  Execution execution{{}, std::move(state)};
  while (const std::optional<int> given = session.next_action()) {
    const Action& action = problem.actions[*given];
    REQUIRE(holds(problem.formulas, action.precondition, execution.final));
    execution.actions.push_back(*given);
    REQUIRE(execution.actions.size() < 1000);
    session.update(action.observed ? std::optional<bool>(execution.final[*action.observed]) : std::nullopt);
    execution.final = progress(problem.formulas, action, execution.final);
  }
  return execution;
}

}  // namespace

TEST_CASE("a problem whose goal holds initially needs no action") {
  const auto pr = empty_problem();
  pr->goal = ~done;
  Setup setup(pr);
  SdrSession session(setup.planner, setup.belief);
  CHECK(session.next_action() == std::nullopt);
  CHECK(setup.run->metrics.counts.count("classical_planner") == 0);
}

TEST_CASE("an action is given until its outcome is reported") {
  const auto pr = empty_problem();
  pr->add_sensing_action("look", always, 0);
  pr->add_action("if p", p, {{always, done}});
  pr->add_action("if not p", ~p, {{always, done}});
  Setup setup(pr);
  SdrSession session(setup.planner, setup.belief);
  CHECK_THROWS_AS(session.update(std::nullopt), std::invalid_argument);
  CHECK(session.given() == std::nullopt);
  CHECK(session.next_action() == 0);
  CHECK(session.next_action() == 0);
  CHECK_THROWS_AS(session.update(std::nullopt), std::invalid_argument);
  CHECK(session.given() == 0);
  session.update(false);
  CHECK(session.given() == std::nullopt);
  CHECK(session.next_action() == 2);
  CHECK_THROWS_AS(session.update(true), std::invalid_argument);
  session.update(std::nullopt);
  CHECK(session.next_action() == std::nullopt);
}

TEST_CASE("a sensing action whose outcome is known is skipped, even where it would not be applicable") {
  // Exactly one of p and q holds, so q is known after looking at p, whatever that shows.
  const auto pr = empty_problem();
  pr->initial.oneofs = {{p, q}};
  pr->add_sensing_action("look p", always, 0);
  pr->add_sensing_action("look q", r, 1);
  pr->add_action("wait", always, {});
  pr->add_action("finish", always, {{always, done}});
  pr->add_action("allow to look", always, {{always, r}});  // without it, no operator might stand for "look q"
  using Outcome = ClassicalResult::Outcome;
  for (bool value : {false, true}) {
    const auto script = std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{
        {Outcome::Plan, {0, 1, 2, 1, 3}, ""}, {Outcome::Plan, {1, 2, 1, 3}, ""}});  // the second one after a surprise
    Setup setup(pr, 0, 1, script);
    SdrSession session(setup.planner, setup.belief);
    State initial(4);
    initial.assign(value ? p : q);
    CHECK(execute(*pr, session, initial).actions == std::vector<int>{0, 2, 3});
  }
}

TEST_CASE("a plan that has nothing left but sensing actions with a known outcome has failed") {
  const auto pr = empty_problem();
  pr->add_sensing_action("look", always, 3);
  pr->add_action("finish", always, {{always, done}});
  using Outcome = ClassicalResult::Outcome;
  const auto script = std::make_shared<ScriptedPlanner>(
      std::vector<ClassicalResult>{{Outcome::Plan, {0}, ""}, {Outcome::Plan, {1}, ""}});
  Setup setup(pr, 1, 1, script);  // with this seed, p is true in s', so the witness is another world
  SdrSession session(setup.planner, setup.belief);
  CHECK(session.next_action() == 1);
  CHECK(setup.run->metrics.counts.at("goal_witness") == 1);
}

TEST_CASE("an observation settles what was true before it was overwritten") {
  // "copy" remembers p in r and clears p; reading r then says what p was, which decides how to finish.
  const auto pr = empty_problem();
  pr->initial.known.insert(~r);
  pr->initial.constraints = {
      pr->formulas.disjunction({pr->formulas.conjunction({p, q}), pr->formulas.conjunction({~p, ~q})})};
  pr->add_action("copy", always, {{p, r}, {always, ~p}});
  pr->add_sensing_action("read r", always, 2);
  pr->add_action("finish", pr->formulas.conjunction({q, ~p}), {{always, done}});
  pr->add_action("finish otherwise", pr->formulas.conjunction({~q, ~p}), {{always, done}});
  for (bool value : {true, false}) {
    Setup setup(pr);
    SdrSession session(setup.planner, setup.belief);
    State initial(4);
    initial.assign({0, value});
    initial.assign({1, value});
    const Execution execution = execute(*pr, session, initial);
    CHECK(execution.actions == std::vector<int>{0, 1, value ? 2 : 3});
  }
}

TEST_CASE("a conformant problem accumulates a witness for every way to fail") {
  // The goal is one of three "try" actions away, and nothing tells which.
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "r", "done"});
  pr->initial.known.insert(~done);
  pr->initial.oneofs = {{p, q, r}};
  pr->goal = done;
  for (Literal l : {p, q, r}) pr->add_action("try", always, {{l, done}});
  Setup setup(pr, 0, 1);
  SdrSession session(setup.planner, setup.belief);
  State initial(4);
  initial.assign(r);
  const Execution execution = execute(*pr, session, initial);
  CHECK(execution.final[3]);
  CHECK(setup.run->metrics.counts.at("goal_witness") == 2);  // s' and two witnesses are all worlds
}

TEST_CASE("a goal that is only assumed to hold needs no action until a witness says that it may not") {
  const auto pr = std::make_shared<Problem>(std::vector<std::string>{"done"});
  pr->add_action("finish", always, {{always, Literal(0, true)}});
  pr->goal = Literal(0, true);
  Setup setup(pr, 0, 1);  // with this seed, the goal holds in s', so the first plan is empty
  std::vector<std::string> events;
  setup.run->trace = Trace(TraceLevel::Plans, [&](const TraceEvent& event) { events.push_back(event.name); });
  SdrSession session(setup.planner, setup.belief);
  CHECK(session.next_action() == 0);
  CHECK(events == std::vector<std::string>{"plan", "goal_witness", "plan"});
  CHECK(setup.run->metrics.counts.at("sampling") == 1);
  CHECK(setup.run->metrics.counts.at("goal_witness") == 1);
  CHECK(setup.run->metrics.counts.at("classical_planner") == 2);
  session.update(std::nullopt);
  CHECK(session.next_action() == std::nullopt);
}

TEST_CASE("the rest of a plan is not executed once the goal is known") {
  const auto pr = empty_problem();
  pr->add_action("finish", always, {{always, done}});
  pr->add_action("wait", always, {});
  using Outcome = ClassicalResult::Outcome;
  Setup setup(pr, 0, 1, std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, {0, 1}, ""}}));
  SdrSession session(setup.planner, setup.belief);
  CHECK(session.next_action() == 0);
  session.update(std::nullopt);
  CHECK(session.next_action() == std::nullopt);
}

TEST_CASE("copies of a session share its plan") {
  const auto pr = empty_problem();
  pr->add_action("wait", always, {});
  using Outcome = ClassicalResult::Outcome;
  const auto script =
      std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, std::vector<int>(100000, 0), ""}});
  Setup setup(pr, 0, 1, script);
  SdrSession session(setup.planner, setup.belief);
  session.next_action();
  const std::size_t before = allocated_bytes;
  SdrSession copy = session;
  copy.update(std::nullopt);
  CHECK(copy.next_action() == 0);
  CHECK(allocated_bytes - before < 10000);
}

TEST_CASE("a session reports what it does and why it plans again") {
  const auto pr = empty_problem();
  pr->initial.known.insert(~r);
  pr->add_action("dream", Formula(false), {});  // no operator stands for it
  pr->add_sensing_action("check", always, 1);
  pr->add_sensing_action("look", always, 0);
  pr->add_action("finish", p, {{always, done}});
  pr->add_action("fix", ~p, {{always, p}});
  // The first plan fails where p is false. The second one checks and looks, and sees at last what it does not expect.
  using Outcome = ClassicalResult::Outcome;
  const auto script = std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{
      {Outcome::Plan, {2}, ""}, {Outcome::Plan, {0, 1, 2}, ""}, {Outcome::Plan, {3, 2}, ""}});
  Setup setup(pr, 12, 1, script);  // with this seed, p is true in s', and q is false
  std::vector<std::string> reports, on_plans;
  setup.run->trace = Trace(TraceLevel::Branches, [&](const TraceEvent& event) {
    std::string report = event.name;
    for (const auto& [name, value] : event.values) {
      if (const auto* words = std::get_if<std::string>(&value)) report += " " + *words;
      if (const auto* flag = std::get_if<bool>(&value)) report += *flag ? " yes" : " no";
      if (const auto* number = std::get_if<std::int64_t>(&value)) report += " " + std::to_string(*number);
      if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        for (const std::string& word : *list) report += " " + word;
      }
    }
    reports.push_back(report);
    if (event.level == TraceLevel::Plans) on_plans.push_back(report);
  });
  SdrSession session(setup.planner, setup.belief);
  session.next_action();
  session.next_action();  // the same one
  session.update(false);
  session.next_action();
  session.update(false);
  session.next_action();
  // A plan comes with the numbers of worlds and of witnesses among them. In the end, s' is the witness.
  CHECK(reports == std::vector<std::string>{"plan 1 0 finish", "precondition_witness finish 1",
                                            "plan 2 1 check look finish", "action check", "observation not q yes",
                                            "action look", "observation not p no", "plan 1 1 fix finish",
                                            "action fix"});
  CHECK(on_plans == std::vector<std::string>{"plan 1 0 finish", "precondition_witness finish 1",
                                             "plan 2 1 check look finish", "observation not p no",
                                             "plan 1 1 fix finish"});
}

TEST_CASE("a call that throws leaves the session as it was") {
  const auto pr = empty_problem();
  pr->add_sensing_action("look", always, 0);
  pr->add_action("fix", ~p, {{always, p}});
  pr->add_action("finish", p, {{always, done}});
  Setup setup(pr, 1, 1);  // with this seed, p is true in s'
  SdrSession session(setup.planner, setup.belief);
  const auto now = [&] {
    const Situation& situation = session.situation();
    return std::tuple(session.given(), situation.belief, situation.sample, situation.witnesses);
  };
  const auto repeat = [&](const auto& call) {
    for (int allocations = 1;; ++allocations) {  // the first allocation fails, then the second, and so on
      const auto before = now();
      try {
        allocations_left = allocations;
        call();
        allocations_left = 0;
        CHECK(allocations > 1);
        return;
      } catch (const std::bad_alloc&) {
        REQUIRE((now() == before));
        REQUIRE(allocations < 10000);
      } catch (...) {
        allocations_left = 0;  // so that there is memory to report it
        throw;
      }
    }
  };
  for (int action : {0, 1, 2}) {
    setup.run->deadline.start(0.0);
    CHECK_THROWS_AS(session.next_action(), Interrupted);
    setup.run->deadline.start(std::nullopt);
    repeat([&] { session.next_action(); });
    CHECK(session.given() == action);
    repeat([&] { session.update(action == 0 ? std::optional<bool>(false) : std::nullopt); });
  }
  CHECK(session.next_action() == std::nullopt);
}

TEST_CASE("random problems: every action is safe, and the goal is reached where there are no dead ends") {
  Rng rng(7);
  int reached = 0;
  for (int round = 0; round < 500; ++round) {
    RandomProblemOptions options;
    options.formula_depth = round % 3;
    options.sensing_actions = round % 4;
    if (round % 10 == 0) {  // so much to evaluate that some problems take helper operators
      options.formula_depth = 2;
      options.actions = 14;
    }
    if (round % 14 == 2) {
      options.facts = 9;
      options.hidden = 8;
      options.long_oneof = true;
    }
    const auto pr =
        round % 2 == 0 ? random_problem(options, rng) : random_corridor(1 + round % 3, 4, rng, round % 4 == 1);
    const BeliefSpace space = explore_beliefs(*pr);
    const Setup worlds(pr);
    for (const World& world : worlds.belief->worlds()) {
      const Setup setup(pr, round, 1 + round % 7);
      SdrSession session(setup.planner, belief_of(setup, round % 8 < 2));
      try {
        const Execution execution = execute(*pr, session, world.initial);
        REQUIRE(holds(pr->formulas, pr->goal, execution.final));
        ++reached;
      } catch (const PlanningFailure& failure) {
        REQUIRE(failure.outcome == ClassicalResult::Outcome::Exhausted);
        REQUIRE_FALSE(space.dead_end_free);
      }
    }
  }
  CHECK(reached > 300);
}
