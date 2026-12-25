// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "classical/classical_task.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"

namespace cpor {

/// Turns "reach the goal in each of these worlds, whichever is the real one" into a classical task (SDR §3.2).
///
/// The plans of the task are exactly the action sequences that, when every sensing action shows what it shows in
/// the first world, are applicable and reach the goal in every world that the observations have not refuted.
class KnowledgeTranslation {
 public:
  /// `worlds` are different, not empty, and start with s', the world that is assumed to be the real one. Their
  /// current states are the ones to plan from. Throws UnsupportedProblem if a formula cannot be compiled.
  KnowledgeTranslation(const Problem& problem, const std::vector<World>& worlds);

  const ClassicalTask& task() const { return task_; }

  /// The actions of the problem that a plan of task() stands for.
  std::vector<int> actions_of(const std::vector<int>& plan) const;

 private:
  ClassicalTask task_;
  std::vector<int> action_of_operator_;  // -1 for an operator that only evaluates a condition
};

}  // namespace cpor
