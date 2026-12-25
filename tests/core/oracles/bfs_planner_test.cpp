// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/bfs_planner.hpp"

#include <doctest/doctest.h>

#include <new>
#include <numeric>
#include <vector>

using namespace cpor;
using Outcome = ClassicalResult::Outcome;

namespace {

/// Counts up in binary: operator i sets bit i if all lower bits are set, and clears them. Operator `bits` does nothing.
ClassicalTask counter(int bits, std::vector<int> goal) {
  ClassicalTask task{bits, {}, std::move(goal), {}};
  for (int i = 0; i < bits; ++i) {
    std::vector<int> lower(i);
    std::iota(lower.begin(), lower.end(), 0);
    task.operators.push_back({lower, {{{}, {i}, lower}}});
  }
  task.operators.push_back({});
  return task;
}

ClassicalResult solve(const ClassicalTask& task, std::size_t max_states = 1000) {
  Deadline deadline;
  return BfsPlanner(max_states).solve(task, deadline);
}

}  // namespace

TEST_CASE("breadth-first search finds a shortest plan") {
  const ClassicalResult result = solve(counter(3, {0, 2}));
  CHECK(result.outcome == Outcome::Plan);
  CHECK(result.plan == std::vector<int>{0, 1, 0, 2, 0});

  // The same with a shortcut whose use costs two steps.
  ClassicalTask task = counter(3, {0, 2});
  task.operators.push_back({{1}, {{{}, {0, 2}, {}}}});
  CHECK(solve(task).plan == std::vector<int>{0, 1, 4});
}

TEST_CASE("a goal that holds already needs no operator") {
  const ClassicalResult result = solve(counter(2, {}));
  CHECK(result.outcome == Outcome::Plan);
  CHECK(result.plan.empty());
}

TEST_CASE("only an exhausted search says that there is no plan") {
  ClassicalTask task = counter(3, {3});
  task.facts = 4;  // no operator adds the last one
  CHECK(solve(task, 8).outcome == Outcome::Exhausted);
  const ClassicalResult cut_off = solve(task, 7);
  CHECK(cut_off.outcome == Outcome::CutOff);
  CHECK(cut_off.reason == "more than 7 states were reached");
}

TEST_CASE("the deadline interrupts breadth-first search") {
  Deadline deadline;
  deadline.start(0.0);
  CHECK(BfsPlanner(1000).solve(counter(3, {2}), deadline).outcome == Outcome::Interrupted);
}

TEST_CASE("running out of memory is an outcome of breadth-first search") {
  Deadline deadline([] { throw std::bad_alloc(); });  // stands for an allocation that fails during the search
  CHECK(BfsPlanner(1000).solve(counter(3, {2}), deadline).outcome == Outcome::OutOfMemory);
}
