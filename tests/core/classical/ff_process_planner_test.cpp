// SPDX-License-Identifier: GPL-3.0-or-later
#include "classical/ff_process_planner.hpp"

#include <doctest/doctest.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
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
  deadline.start(60.0);  // only a call that hangs takes so long
  return FfProcessPlanner(UP_CPOR_FF_HELPER).solve(task, deadline);
}

}  // namespace

#ifndef __APPLE__
// The linker calls these functions __wrap_ and those of the system, which they replace, __real_ (-Wl,--wrap=send).
// NOLINTBEGIN(bugprone-reserved-identifier)
thread_local int sends_to_disturb = 0;
thread_local int recvs_to_disturb = 0;
thread_local int error_of_recv = 0;
thread_local pid_t ended = 0;    // the last process that this thread has waited for
thread_local int late_uses = 0;  // calls of this thread that name that process after its end

extern "C" {
ssize_t __real_send(int socket, const void* data, std::size_t size, int flags);
ssize_t __real_recv(int socket, void* data, std::size_t size, int flags);
pid_t __real_waitpid(pid_t pid, int* status, int options);
int __real_kill(pid_t pid, int signal);

ssize_t __wrap_send(int socket, const void* data, std::size_t size, int flags) {
  if (sends_to_disturb == 0) return __real_send(socket, data, size, flags);
  if (--sends_to_disturb == 2) return __real_send(socket, data, size - 1, flags);
  errno = ENOBUFS;
  return -1;
}
ssize_t __wrap_recv(int socket, void* data, std::size_t size, int flags) {
  if (recvs_to_disturb == 0) return __real_recv(socket, data, size, flags);
  --recvs_to_disturb;
  errno = error_of_recv;
  return -1;
}
pid_t __wrap_waitpid(pid_t pid, int* status, int options) {
  late_uses += pid == ended;
  const pid_t result = __real_waitpid(pid, status, options);
  if (result > 0) ended = result;
  return result;
}
int __wrap_kill(pid_t pid, int signal) {
  late_uses += pid == ended;
  return __real_kill(pid, signal);
}
}
// NOLINTEND(bugprone-reserved-identifier)

TEST_CASE("a part of the task that the system has not sent, here the last byte, is sent again") {
  sends_to_disturb = 3;
  CHECK(solve({1, {}, {0}, {{{}, {{{}, {0}, {}}}}}}).plan == std::vector<int>{0});
  CHECK(sends_to_disturb == 0);
}

TEST_CASE("an answer that cannot be read yet is read later, and an error that lasts ends the call") {
  const ClassicalTask task{1, {}, {0}, {{{}, {{{}, {0}, {}}}}}};
  for (const int error : {EAGAIN, EINTR}) {
    recvs_to_disturb = 3;
    error_of_recv = error;
    CHECK(solve(task).plan == std::vector<int>{0});
    CHECK(recvs_to_disturb == 0);
  }
  for (const auto& [error, outcome] : {std::pair{ENOMEM, Outcome::OutOfMemory}, {EBADF, Outcome::InternalError}}) {
    recvs_to_disturb = 1000;
    error_of_recv = error;
    const ClassicalResult result = solve(task);
    CHECK(result.outcome == outcome);
    CHECK(result.reason.find("cannot read the answer of the FF helper: ") == 0);
    CHECK(recvs_to_disturb == 999);
  }
  recvs_to_disturb = 0;
}

TEST_CASE("the number of a process that has ended is not used any more, because another process can get it") {
  ended = 0;
  late_uses = 0;
  CHECK(solve({1, {0}, {0}, {}}).outcome == Outcome::Plan);
  CHECK(ended != 0);
  CHECK(late_uses == 0);
}

TEST_CASE("an answer is also read if the helper has ended in the meantime") {
  int looks = 0;
  const auto look = [&] {  // the task is sent after the first look
    siginfo_t info;
    if (++looks == 2) ::waitid(P_ALL, 0, &info, WEXITED | WNOWAIT);
  };
  Deadline deadline(look, Deadline::Clock::duration::zero());
  const ClassicalTask task{1, {}, {0}, {{{}, {{{}, {0}, {}}}}}};
  CHECK(FfProcessPlanner(UP_CPOR_FF_HELPER).solve(task, deadline).plan == std::vector<int>{0});
  CHECK(looks >= 2);
}
#endif

TEST_CASE("the plan is empty if the goal is true at the start") {
  for (const ClassicalTask& task : {ClassicalTask{1, {0}, {0}, {}}, ClassicalTask{0, {}, {}, {}}}) {
    const ClassicalResult result = solve(task);
    CHECK(result.outcome == Outcome::Plan);
    CHECK(result.plan.empty());
  }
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

TEST_CASE("the deadline is looked at again and again during a search") {
  // The two facts of the goal exclude each other. The other 80 are 40 switches, so the search does not end.
  ClassicalTask task{82, {}, {80, 81}, {{{}, {{{}, {80}, {81}}}}, {{}, {{{}, {81}, {80}}}}}};
  for (int off = 0; off < 80; off += 2) {
    task.initial.push_back(off);
    task.operators.push_back({{off}, {{{}, {off + 1}, {off}}}});
    task.operators.push_back({{off + 1}, {{{}, {off}, {off + 1}}}});
  }
  int polls = 0;
  const auto stop_at_the_fifth = [&] {
    if (++polls == 5) throw std::runtime_error("stop");
  };
  Deadline deadline(stop_at_the_fifth, std::chrono::milliseconds(0));
  deadline.start(3.0);
  CHECK_THROWS_WITH(FfProcessPlanner(UP_CPOR_FF_HELPER).solve(task, deadline), "stop");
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
