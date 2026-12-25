// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "classical/classical_task.hpp"
#include "util/deadline.hpp"

namespace cpor {

/// The answer of a classical planner. Only Exhausted says that there is no plan.
struct ClassicalResult {
  enum class Outcome { Plan, Exhausted, Unsupported, CutOff, OutOfMemory, Interrupted, InternalError };

  Outcome outcome;
  std::vector<int> plan;  // operator numbers; may be empty
  std::string reason;     // for every outcome but Plan
};

class ClassicalPlanner {
 public:
  virtual ~ClassicalPlanner() = default;

  /// Never throws for a reason that lies in the task or in the search; those are outcomes.
  virtual ClassicalResult solve(const ClassicalTask& task, Deadline& deadline) = 0;
};

}  // namespace cpor
