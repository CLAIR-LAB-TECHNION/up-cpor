// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/cpor_planner.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/planning.hpp"
#include "oracles/belief_space.hpp"
#include "oracles/random_problems.hpp"
#include "sdr/conjunctive_form.hpp"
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

/// One can look whether something is open, but the action that reaches the goal does not depend on it. "Other" is
/// hidden and "ready" is false, and nothing depends on them.
std::shared_ptr<Problem> idle_look() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"open", "through", "other", "ready"});
  for (int fact : {1, 3}) pr->initial.known.insert(Literal(fact, false));
  pr->goal = Literal(1, true);
  pr->add_sensing_action("look", always, 0);
  pr->add_action("jump", always, {{always, Literal(1, true)}});
  return pr;
}

/// Plans offline and checks the result against the exact belief space. False if there is no plan.
bool check(const std::shared_ptr<Problem>& problem, const BeliefSpace& space, const Setup& setup,
           const Belief::Ptr& belief, bool reuse) {
  CporPlanner planner(setup.planner, belief, reuse);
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

/// A seed with which the plans of an initial situation are made for a world that satisfies `l`.
std::uint64_t seed_for(Literal l, const std::shared_ptr<Problem>& problem) {
  const Setup setup(problem);
  for (std::uint64_t seed = 0; seed < 1000; ++seed) {
    Rng rng(seed);
    if (RandomSampler(*problem).sample(*setup.belief, 1, rng).front().initial.satisfies(l)) return seed;
  }
  throw std::logic_error("no seed gives such a world");
}

PlanGraph solve(const Setup& setup, bool reuse = true) {
  CporPlanner planner(setup.planner, setup.belief, reuse);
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

TEST_CASE("a problem without an initial state is refused") {
  const auto pr = doors();
  pr->initial.oneofs.emplace_back();
  const Setup setup(pr);
  CHECK_THROWS_AS(solve(setup), UnsupportedProblem);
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
    CHECK(first_flaw(*pr, solve(setup, reuse)) == "");
  }
}

TEST_CASE("a sensing action whose outcome is known is left out") {
  const auto pr = idle_look();
  using Outcome = ClassicalResult::Outcome;
  const Setup setup(pr, 0, 2,
                    std::make_shared<ScriptedPlanner>(
                        std::vector<ClassicalResult>{{Outcome::Plan, {0, 0, 1}, ""}, {Outcome::Plan, {0, 1}, ""}}));
  const PlanGraph graph = solve(setup, false);
  CHECK(first_flaw(*pr, graph) == "");
  CHECK(graph.nodes.size() == 3);  // "look" once, and "jump" after each of its outcomes

  // It is open in every world, which the belief of the planner finds out only when it is asked.
  const Literal open(0, true), other(2, true);
  pr->initial.constraints = {pr->formulas.disjunction({open, other}), pr->formulas.disjunction({open, ~other})};
  const Setup asked(pr, 0, 2,
                    std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, {0, 1}, ""}}));
  CporPlanner planner(asked.planner, belief_of(asked, false));
  planner.solve();
  CHECK(planner.graph().nodes.size() == 1);
}

TEST_CASE("a plan that fails is followed by one for the same sample and a witness") {
  // The first plan has a sensing action that may not be applicable.
  const Literal other(2, true);
  const auto pr = idle_look();
  pr->actions[0].precondition = other;
  pr->add_action("make other", always, {{always, other}});
  using Outcome = ClassicalResult::Outcome;
  const Setup setup(pr, seed_for(other, pr), 1,
                    std::make_shared<ScriptedPlanner>(
                        std::vector<ClassicalResult>{{Outcome::Plan, {0, 1}, ""}, {Outcome::Plan, {2, 0, 1}, ""}}));
  const PlanGraph graph = solve(setup);
  CHECK(first_flaw(*pr, graph) == "");
  CHECK(graph.nodes.size() == 3);
  CHECK(setup.run->metrics.counts.at("sampling") == 1);

  // The goal holds in the sample, but not in every world.
  pr->goal = other;
  const Setup ends(pr, seed_for(other, pr), 1,
                   std::make_shared<ScriptedPlanner>(
                       std::vector<ClassicalResult>{{Outcome::Plan, {}, ""}, {Outcome::Plan, {2}, ""}}));
  CHECK(first_flaw(*pr, solve(ends)) == "");
  CHECK(ends.run->metrics.counts.at("sampling") == 1);
}

TEST_CASE("the rest of a plan is left out where the goal is known") {
  const auto pr = idle_look();
  using Outcome = ClassicalResult::Outcome;
  const Setup setup(pr, 0, 2,
                    std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, {1, 0}, ""}}));
  const PlanGraph graph = solve(setup);
  CHECK(first_flaw(*pr, graph) == "");
  CHECK(graph.nodes.size() == 1);  // no "look" after "jump"

  // The goal is also reached where it is open. Then the "jump" that was planned for the other outcome is not used.
  const Literal open(0, true);
  pr->goal = pr->formulas.disjunction({pr->goal, open});
  const Setup either(pr, seed_for(~open, pr), 1,
                     std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, {0, 1}, ""}}));
  CHECK(solve(either).nodes.at(0).next == std::array<int, 2>{1, PlanGraph::kGoal});
}

TEST_CASE("a sensing action branches, and the plan goes on where it was made for the outcome") {
  for (std::uint64_t seed = 0; seed < 10; ++seed) {
    const Setup setup(doors(), seed, 3);
    const PlanGraph graph = solve(setup, false);
    CHECK(first_flaw(*setup.problem, graph) == "");
    CHECK(graph.nodes.size() == 5);                                 // two doors to try, three ways to walk
    CHECK(setup.run->metrics.counts.at("classical_planner") == 3);  // one plan for every way to walk
  }
}

TEST_CASE("a failure and a stop leave the part of the graph that was built") {
  const auto pr = doors();
  pr->actions.pop_back();  // no way through the last door
  const Setup setup(pr);
  CporPlanner planner(setup.planner, setup.belief);
  CHECK_THROWS_AS(planner.solve(), PlanningFailure);
  REQUIRE(planner.graph().nodes.size() > 0);
  CHECK_FALSE(planner.requirements(0));  // its plan is not finished
  int finished = 0;
  for (std::size_t node = 0; node < planner.graph().nodes.size(); ++node) {
    finished += planner.requirements(static_cast<int>(node)) != nullptr;
  }
  CHECK(finished > 0);

  using Outcome = ClassicalResult::Outcome;
  const Setup scripted(idle_look(), 0, 2,
                       std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{
                           {Outcome::Plan, {0, 1}, ""}, {Outcome::CutOff, {}, "too large"}}));
  CporPlanner stopped(scripted.planner, scripted.belief, false);
  CHECK_THROWS_WITH_AS(stopped.solve(), "after node 0 (look): too large", PlanningFailure);
  const PlanGraph& graph = stopped.graph();
  REQUIRE(graph.nodes.size() == 2);
  CHECK(graph.root == 0);
  CHECK(std::minmax({graph.nodes[0].next[0], graph.nodes[0].next[1]}) == std::minmax({PlanGraph::kOpen, 1}));

  const Setup at_once(idle_look(), 0, 2,
                      std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::CutOff, {}, "broken"}}));
  CHECK_THROWS_WITH_AS(solve(at_once), "at the start: broken", PlanningFailure);
}

TEST_CASE("every solve starts anew") {
  // The first solve fails after "look", where "jump" may not be applicable. The other outcome is still open then.
  const Literal other(2, true);
  const auto pr = idle_look();
  pr->actions[1].precondition = other;
  pr->add_action("make other", always, {{always, other}});
  using Outcome = ClassicalResult::Outcome;
  const ClassicalResult direct{Outcome::Plan, {2, 1}, ""};
  const Setup setup(pr, seed_for(other, pr), 1,
                    std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{
                        {Outcome::Plan, {0, 1}, ""}, {Outcome::CutOff, {}, ""}, direct, direct}));
  CporPlanner planner(setup.planner, setup.belief);
  CHECK_THROWS_AS(planner.solve(), PlanningFailure);
  for (int solve = 0; solve < 2; ++solve) {
    planner.solve();
    REQUIRE(planner.graph().nodes.size() == 2);
    CHECK(first_flaw(*pr, planner.graph()) == "");
  }
}

TEST_CASE("a part whose goal follows from an observation can be reused") {
  // One of d and e holds, and the goal is e or f. The plan tries d; if it is false, e holds and nothing is left to do.
  // The same with "not d" in place of d.
  const Literal e(1, true), f(2, true);
  for (Literal d : {Literal(0, true), Literal(0, false)}) {
    auto pr = std::make_shared<Problem>(std::vector<std::string>{"d", "e", "f"});
    pr->initial.known.insert(~f);
    pr->initial.oneofs = {{d, e}};
    pr->goal = pr->formulas.disjunction({e, f});
    pr->add_sensing_action("try", always, d.fact());
    pr->add_action("make f", d, {{always, f}});
    for (bool exact : {false, true}) {
      const Setup setup(pr);
      CporPlanner planner(setup.planner, belief_of(setup, exact));
      planner.solve();
      CHECK(first_flaw(*pr, planner.graph()) == "");
      REQUIRE(planner.graph().nodes.size() == 2);
      REQUIRE(planner.requirements(planner.graph().root));
      CHECK(planner.requirements(planner.graph().root)->observations->at(e) == std::vector<std::vector<Literal>>{{~d}});
    }
  }
}

TEST_CASE("a finished part is also used in the middle of a plan") {
  // One gets ready in different ways after the two outcomes of "look", and then "jump" is the same. Where one of the
  // ways is impossible, it is not among the operators, so 2 stands for either.
  const Literal open(0, true), ready(3, true);
  const auto pr = idle_look();
  pr->actions[1].precondition = ready;
  pr->add_action("get ready", open, {{always, ready}});
  pr->add_action("break in", ~open, {{always, ready}});
  using Outcome = ClassicalResult::Outcome;
  const Setup setup(pr, seed_for(open, pr), 1,
                    std::make_shared<ScriptedPlanner>(
                        std::vector<ClassicalResult>{{Outcome::Plan, {0, 2, 1}, ""}, {Outcome::Plan, {2, 1}, ""}}));
  CporPlanner planner(setup.planner, setup.belief);
  planner.solve();
  CHECK(first_flaw(*pr, planner.graph()) == "");
  CHECK(planner.graph().nodes.size() == 4);
  for (int node = 0; node < 4; ++node) CHECK(planner.requirements(node));  // so all of them are finished
}

TEST_CASE("a part needs what was known before its action") {
  // The action uses up c. That c holds is recorded from the beginning or only when the precondition is tested.
  const Literal c(0, true), p(1, true), x(2, true);
  for (bool recorded : {true, false}) {
    auto pr = std::make_shared<Problem>(std::vector<std::string>{"c", "p", "x"});
    pr->initial.known.insert(~p);
    if (recorded) {
      pr->initial.known.insert(c);
    } else {
      pr->initial.constraints = {pr->formulas.disjunction({c, x}), pr->formulas.disjunction({c, ~x})};
    }
    pr->goal = p;
    pr->add_action("use", c, {{c, p}, {always, ~c}});
    const Setup setup(pr);
    CporPlanner planner(setup.planner, belief_of(setup, false));
    planner.solve();
    REQUIRE(planner.requirements(0));
    CHECK(planner.requirements(0)->known.literals() == std::vector<Literal>{c});
  }
}

TEST_CASE("branches and reused parts are reported, and the reused ones are counted") {
  using Outcome = ClassicalResult::Outcome;
  const Literal ready(3, true);
  const auto pr = idle_look();
  pr->actions[1].precondition = ready;
  pr->add_action("get ready", always, {{always, ready}});
  pr->add_sensing_action("look elsewhere", always, 2);
  const Setup setup(pr, 0, 2,
                    std::make_shared<ScriptedPlanner>(std::vector<ClassicalResult>{{Outcome::Plan, {0, 2, 3, 1}, ""}}));
  std::vector<TraceEvent> events;
  setup.run->trace = Trace(TraceLevel::Branches, [&](const TraceEvent& event) {
    if (event.level == TraceLevel::Branches) events.push_back(event);
  });
  const PlanGraph graph = solve(setup);
  REQUIRE(graph.nodes.size() == 4);
  CHECK(graph.nodes[0].next == std::array<int, 2>{1, 1});  // the same after both outcomes
  CHECK(graph.nodes[2].next == std::array<int, 2>{3, 3});
  CHECK(setup.run->metrics.counts.at("reuse") == 2);
  CHECK(setup.run->metrics.counts.at("reuse_test") == 6);  // at every place where the goal was not reached
  using Values = std::vector<std::pair<std::string, TraceEvent::Value>>;
  std::vector<std::pair<std::string, Values>> reported;
  for (const TraceEvent& event : events) reported.emplace_back(event.name, event.values);
  using std::int64_t;
  CHECK((reported == std::vector<std::pair<std::string, Values>>{
                         {"branch", {{"node", int64_t{0}}, {"action", std::string("look")}}},
                         {"branch", {{"node", int64_t{2}}, {"action", std::string("look elsewhere")}}},
                         {"reuse", {{"node", int64_t{3}}, {"after", int64_t{2}}}},
                         {"reuse", {{"node", int64_t{1}}, {"after", int64_t{0}}}}}));
}

TEST_CASE("the deadline stops the construction") {
  const Setup setup(doors());
  setup.run->deadline.start(0.0);
  CHECK_THROWS_AS(solve(setup), Interrupted);
}

TEST_CASE("random problems: the plan is valid, and there is one where there are no dead ends") {
  Rng rng(11);
  int solved = 0, conformant = 0, helped = 0;
  for (int round = 0; round < 800; ++round) {
    RandomProblemOptions options;
    options.formula_depth = round % 3;
    options.sensing_actions = round / 2 % 5;
    options.facts = 5 + round % 2;
    options.hidden = 2 + round % 3;
    if (round % 7 == 1) {
      options.facts = 9;
      options.hidden = 8;
      options.long_oneof = true;
    } else if (round % 5 < 2) {  // so much to evaluate that some problems take helper operators
      options.facts = 5;
      options.formula_depth = 2;
      options.actions = 14;
    }
    const auto pr = random_problem(options, rng);
    const BeliefSpace space = explore_beliefs(*pr);
    const Setup setup(pr, round, 1 + round % 3);
    if (check(pr, space, setup, belief_of(setup, round % 4 < 2), true)) {
      ++solved;
      conformant += options.sensing_actions == 0;
      const ConjunctiveForm form(*pr, setup.run->deadline);
      const auto is_helper = [](const ConjunctiveForm::Operator& op) { return !op.action; };
      helped += std::any_of(form.operators().begin(), form.operators().end(), is_helper);
    }
  }
  CHECK(solved > 200);
  CHECK(conformant > 20);
  CHECK(helped > 5);
}

TEST_CASE("random corridors: plans that branch and reuse their parts are valid") {
  Rng rng(17);
  int solved = 0, reused = 0;
  for (int round = 0; round < 1500; ++round) {
    const auto pr = random_corridor(1 + round % 3, round % 25 == 0 ? 8 : 3 + round % 3, rng, round % 2 == 0);
    const BeliefSpace space = explore_beliefs(*pr);
    for (bool reuse : {false, true}) {
      const Setup setup(pr, round, 1 + round % 3);
      solved += check(pr, space, setup, belief_of(setup, round % 4 < 2), reuse);
      reused += setup.run->metrics.counts.count("reuse") > 0;
    }
  }
  CHECK(solved > 1500);
  CHECK(reused > 200);
}

TEST_CASE("a plan that fails is followed by one for one more world, unless an observation comes in between") {
  Rng rng(13);
  int at_the_start = 0, after_observations = 0;
  for (int round = 0; round < 500; ++round) {
    const Setup setup(random_corridor(1 + round % 3, 3 + round % 4, rng, round % 2 == 0), round, 1);
    const auto possible = static_cast<std::int64_t>(setup.belief->worlds().size());
    std::int64_t worlds = 0;  // of the last plan; 0 after an observation
    bool failed = false, observed = false;
    setup.run->trace = Trace(TraceLevel::Branches, [&](const TraceEvent& event) {
      if (event.name == "branch") {
        worlds = 0;
        observed = true;
      } else if (event.name == "plan") {
        const auto now = std::get<std::int64_t>(event.values[0].second);
        REQUIRE(now <= possible);
        if (failed && worlds > 0) {
          REQUIRE(now == worlds + 1);
          ++(observed ? after_observations : at_the_start);
        }
        worlds = now;
      }
      failed = event.name == "precondition_witness" || event.name == "goal_witness";
    });
    try {
      solve(setup, false);
    } catch (const PlanningFailure& failure) {  // the plans before it count as well
      REQUIRE(failure.outcome == ClassicalResult::Outcome::Exhausted);
    }
  }
  CHECK(at_the_start > 100);
  CHECK(after_observations > 20);
}
