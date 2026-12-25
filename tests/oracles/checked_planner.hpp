// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

#include "classical/classical_planner.hpp"

namespace cpor {

/// Gives the answers of a classical planner and throws std::logic_error if one is wrong: a plan is carried out on
/// the task, and the oracle must not find a plan where the planner says that there is none. Other outcomes are not
/// checked, and an answer of the oracle that is neither yes nor no contradicts nothing.
class CheckedPlanner : public ClassicalPlanner {
 public:
  CheckedPlanner(std::shared_ptr<ClassicalPlanner> planner, std::shared_ptr<ClassicalPlanner> oracle);

  ClassicalResult solve(const ClassicalTask& task, Deadline& deadline) override;

 private:
  std::shared_ptr<ClassicalPlanner> planner_;
  std::shared_ptr<ClassicalPlanner> oracle_;
};

}  // namespace cpor
