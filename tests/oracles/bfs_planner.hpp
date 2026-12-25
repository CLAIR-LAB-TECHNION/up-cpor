// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

#include "classical/classical_planner.hpp"

namespace cpor {

/// Breadth-first search: finds a shortest plan or proves that there is none.
class BfsPlanner : public ClassicalPlanner {
 public:
  /// The answer is CutOff if more than `max_states` different states are reached.
  explicit BfsPlanner(std::size_t max_states = 1'000'000) : max_states_(max_states) {}

  ClassicalResult solve(const ClassicalTask& task, Deadline& deadline) override;

 private:
  std::size_t max_states_;
};

}  // namespace cpor
