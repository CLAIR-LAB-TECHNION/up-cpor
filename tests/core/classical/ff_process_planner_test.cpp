// SPDX-License-Identifier: GPL-3.0-or-later
#include "classical/ff_process_planner.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "core/small_stack.hpp"
#include "util/rng.hpp"

using namespace cpor;
using Outcome = ClassicalResult::Outcome;

namespace {

/// The true facts of a state, as bits.
using Facts = std::uint32_t;

Facts bits(const std::vector<int>& facts) {
  Facts result = 0;
  for (const int fact : facts) result |= Facts{1} << fact;
  return result;
}

bool holds(const std::vector<int>& facts, Facts state) { return (bits(facts) & ~state) == 0; }

Facts apply(const ClassicalTask::Operator& op, Facts state) {
  Facts add = 0, del = 0;
  for (const ClassicalTask::Effect& effect : op.effects) {
    if (!holds(effect.condition, state)) continue;
    add |= bits(effect.add);
    del |= bits(effect.del);
  }
  return (state & ~del) | add;
}

/// Whether a goal state can be reached, by looking at every reachable state.
bool solvable(const ClassicalTask& task) {
  std::vector<bool> seen(std::size_t{1} << task.facts);
  std::vector<Facts> states{bits(task.initial)};
  seen[states[0]] = true;
  for (std::size_t i = 0; i < states.size(); ++i) {
    if (holds(task.goal, states[i])) return true;
    for (const ClassicalTask::Operator& op : task.operators) {
      if (!holds(op.precondition, states[i])) continue;
      const Facts next = apply(op, states[i]);
      if (!seen[next]) states.push_back(next);
      seen[next] = true;
    }
  }
  return false;
}

bool is_plan(const ClassicalTask& task, const std::vector<int>& plan) {
  Facts state = bits(task.initial);
  for (const int number : plan) {
    const ClassicalTask::Operator& op = task.operators.at(static_cast<std::size_t>(number));
    if (!holds(op.precondition, state)) return false;
    state = apply(op, state);
  }
  return holds(task.goal, state);
}

/// Few facts and operators, but conflicting effects, repeated facts and empty lists of every kind.
ClassicalTask random_task(std::uint64_t seed) {
  Rng rng(seed);
  ClassicalTask task;
  task.facts = 1 + static_cast<int>(rng.below(10));
  const auto facts = [&](std::uint64_t most) {
    std::vector<int> result(rng.below(most + 1));
    for (int& fact : result) fact = static_cast<int>(rng.below(static_cast<std::uint64_t>(task.facts)));
    return result;
  };
  task.initial = facts(4);
  task.goal = facts(4);
  task.operators.resize(rng.below(9));
  for (ClassicalTask::Operator& op : task.operators) {
    op.precondition = facts(2);
    op.effects.resize(rng.below(4));
    for (ClassicalTask::Effect& effect : op.effects) effect = {facts(2), facts(2), facts(2)};
  }
  return task;
}

ClassicalResult solve(const ClassicalTask& task) {
  Deadline deadline;
  return FfProcessPlanner(UP_CPOR_FF_HELPER).solve(task, deadline);
}

}  // namespace

TEST_CASE("the plan is empty if the goal is true at the start") {
  const ClassicalResult result = solve({1, {0}, {0}, {}});
  CHECK(result.outcome == Outcome::Plan);
  CHECK(result.plan.empty());
}

TEST_CASE("plans of any length, from both searches of FF") {
  // Fact i leads to fact i + 1. The shortcut reaches the goal at once in the relaxed task, but it destroys the fact 0,
  // which is a part of the goal: hill-climbing gets stuck behind it, and best-first search has to walk the whole chain.
  constexpr int kLength = 3000;
  ClassicalTask task{kLength + 2, {0, 1}, {0, kLength + 1}, {}};
  for (int i = 1; i <= kLength; ++i) task.operators.push_back({{i}, {{{}, {i + 1}, {i}}}});
  std::vector<int> chain(kLength);
  std::iota(chain.begin(), chain.end(), 0);
  CHECK(solve(task).plan == chain);
  task.operators.push_back({{}, {{{}, {kLength + 1}, {0}}}});
  CHECK(solve(task).plan == chain);
}

TEST_CASE("a plan that comes back to a state loses the steps in between") {
  // Hill-climbing goes by {1}, {2}, {0}, {1}, {0, 1} and {0, 2} to the goal.
  const ClassicalTask task{
      4, {}, {3}, {{{}, {{{}, {1}, {0}}}}, {{0, 2}, {{{}, {3}, {}}}}, {{1}, {{{}, {2}, {1}}}}, {{}, {{{}, {0}, {2}}}}}};
  CHECK(solve(task).plan == std::vector<int>{0, 3, 2, 1});
}

TEST_CASE("an operator that only deletes can be needed") {
  // The second operator destroys the goal fact 1 as long as fact 0 is true.
  const ClassicalTask task{3, {0, 1}, {1, 2}, {{{}, {{{}, {}, {0}}}}, {{}, {{{}, {2}, {}}, {{0}, {}, {1}}}}}};
  CHECK(solve(task).plan == std::vector<int>{0, 1});
}

TEST_CASE("a fact that one effect deletes and another one adds stays true") {
  const ClassicalTask task{3, {0, 1}, {0, 2}, {{{0}, {{{}, {0, 2}, {}}, {{1}, {}, {0}}}}}};
  CHECK(solve(task).plan == std::vector<int>{0});
}

TEST_CASE("a call needs little of the caller's stack") {
  on_small_stack(64, [] { CHECK(solve({1, {}, {0}, {{{}, {{{}, {0}, {}}}}}}).plan == std::vector<int>{0}); });
}

TEST_CASE("FF agrees with an exhaustive search on random tasks, several helpers at a time") {
  std::atomic<std::uint64_t> next{0};
  std::atomic<int> solved{0}, exhausted{0};
  std::vector<std::thread> threads(4);
  std::vector<std::vector<std::uint64_t>> wrong(threads.size());
  for (std::size_t i = 0; i < threads.size(); ++i) {
    threads[i] = std::thread([&, i] {
      for (std::uint64_t seed = next++; seed < 4000; seed = next++) {
        const ClassicalTask task = random_task(seed);
        const ClassicalResult result = solve(task);
        const bool right = solvable(task) ? result.outcome == Outcome::Plan && is_plan(task, result.plan)
                                          : result.outcome == Outcome::Exhausted;
        if (!right) wrong[i].push_back(seed);
        ++(result.outcome == Outcome::Plan ? solved : exhausted);
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  for (const auto& seeds : wrong) CHECK(seeds == std::vector<std::uint64_t>{});
  CHECK(solved > 1000);
  CHECK(exhausted > 1000);
}
