// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/bfs_planner.hpp"

#include <algorithm>
#include <new>
#include <queue>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "model/state.hpp"
#include "oracles/classical_semantics.hpp"
#include "util/errors.hpp"

namespace cpor {

namespace {

using Outcome = ClassicalResult::Outcome;

struct StateHash {
  std::size_t operator()(const State& state) const { return state.hash(); }
};

/// How a state was reached first. The parent of the initial state is null.
struct Arrival {
  const State* parent;
  int op;
};

using Visited = std::unordered_map<State, Arrival, StateHash>;

/// The operators from the initial state to `state`: walk the parents back, then reverse.
std::vector<int> reconstruct_path(const State& state, const Visited& visited) {
  std::vector<int> path;
  for (Arrival arrival = visited.at(state); arrival.parent; arrival = visited.at(*arrival.parent)) {
    path.push_back(arrival.op);
  }
  std::reverse(path.begin(), path.end());
  return path;
}

ClassicalResult search(const ClassicalTask& task, std::size_t max_states, Deadline& deadline) {
  Visited visited;  // its elements never move, so pointers to the states stay valid
  std::queue<const State*> open_list;
  const auto reach = [&](State state, Arrival arrival) {
    const auto [place, is_new] = visited.emplace(std::move(state), arrival);
    if (is_new) open_list.push(&place->first);
  };

  reach(initial_state(task), {nullptr, -1});
  while (!open_list.empty()) {
    deadline.check();
    const State& state = *open_list.front();
    open_list.pop();
    if (all_true(task.goal, state)) return {Outcome::Plan, reconstruct_path(state, visited), ""};
    for (std::size_t i = 0; i < task.operators.size(); ++i) {
      const ClassicalTask::Operator& op = task.operators[i];
      if (all_true(op.precondition, state)) reach(progress(op, state), {&state, static_cast<int>(i)});
    }
    if (visited.size() > max_states) {
      return {Outcome::CutOff, {}, "more than " + std::to_string(max_states) + " states were reached"};
    }
  }
  return {Outcome::Exhausted, {}, "no reachable state satisfies the goal"};
}

}  // namespace

ClassicalResult BfsPlanner::solve(const ClassicalTask& task, Deadline& deadline) {
  try {
    return search(task, max_states_, deadline);
  } catch (const Interrupted& interruption) {
    return {Outcome::Interrupted, {}, interruption.what()};
  } catch (const std::bad_alloc&) {
    return {Outcome::OutOfMemory, {}, "the reached states do not fit into memory"};
  }
}

}  // namespace cpor
