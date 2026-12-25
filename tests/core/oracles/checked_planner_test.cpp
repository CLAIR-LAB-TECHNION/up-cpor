// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/checked_planner.hpp"

#include <doctest/doctest.h>

#include <new>
#include <stdexcept>

#include "oracles/bfs_planner.hpp"

using namespace cpor;
using Outcome = ClassicalResult::Outcome;

namespace {

/// Gives the same answer to everything.
struct FixedAnswer : ClassicalPlanner {
  explicit FixedAnswer(ClassicalResult fixed) : answer(std::move(fixed)) {}
  ClassicalResult solve(const ClassicalTask&, Deadline&) override { return answer; }
  ClassicalResult answer;
};

struct OutOfMemory : ClassicalPlanner {
  ClassicalResult solve(const ClassicalTask&, Deadline&) override { throw std::bad_alloc(); }
};

/// Operator 0 gives fact 0, operator 1 gives fact 1 for it, operator 2 gives fact 1 but only if fact 0 is true.
const ClassicalTask kTask{2, {}, {1}, {{{}, {{{}, {0}, {}}}}, {{0}, {{{}, {1}, {0}}}}, {{}, {{{0}, {1}, {}}}}}};

ClassicalResult check(ClassicalResult answer, const ClassicalTask& task = kTask, std::size_t max_states = 100) {
  Deadline deadline;
  return CheckedPlanner(std::make_shared<FixedAnswer>(std::move(answer)), std::make_shared<BfsPlanner>(max_states))
      .solve(task, deadline);
}

}  // namespace

TEST_CASE("right answers of a classical planner pass") {
  CHECK(check({Outcome::Plan, {0, 1}, ""}).plan == std::vector<int>{0, 1});
  CHECK(check({Outcome::Plan, {2, 0, 2}, ""}).outcome == Outcome::Plan);
  CHECK(check({Outcome::Exhausted, {}, "why"}, {2, {}, {1}, {}}).reason == "why");
}

TEST_CASE("wrong plans are caught") {
  CHECK_THROWS_WITH_AS(check({Outcome::Plan, {0, 1, 1}, ""}),
                       "the precondition of operator 1 is false at step 2 of the plan 0 1 1", std::logic_error);
  CHECK_THROWS_WITH_AS(check({Outcome::Plan, {3}, ""}), "there is no operator 3 at step 0 of the plan 3",
                       std::logic_error);
  CHECK_THROWS_AS(check({Outcome::Plan, {-1}, ""}), std::logic_error);
  CHECK_THROWS_WITH_AS(check({Outcome::Plan, {2, 0}, ""}), "the goal is false after the plan 2 0", std::logic_error);
}

TEST_CASE("a search that is wrongly said to be exhausted is caught") {
  CHECK_THROWS_WITH_AS(check({Outcome::Exhausted, {}, ""}),
                       "the planner found that there is no plan, but the oracle found the plan 0 1", std::logic_error);
  const ClassicalTask goal_holds_already{2, {1}, {1}, {}};
  CHECK_THROWS_AS(check({Outcome::Exhausted, {}, ""}, goal_holds_already), std::logic_error);
}

TEST_CASE("inconclusive answers are not compared") {
  CHECK(check({Outcome::Exhausted, {}, ""}, kTask, 1).outcome == Outcome::Exhausted);  // the oracle is cut off
  CHECK(check({Outcome::CutOff, {}, ""}).outcome == Outcome::CutOff);
}

TEST_CASE("an exception of the classical planner passes through its check") {
  Deadline deadline;
  CheckedPlanner planner(std::make_shared<OutOfMemory>(), std::make_shared<BfsPlanner>());
  CHECK_THROWS_AS(planner.solve(kTask, deadline), std::bad_alloc);
}
