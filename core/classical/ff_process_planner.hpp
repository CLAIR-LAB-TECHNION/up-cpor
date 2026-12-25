// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <utility>

#include "classical/classical_planner.hpp"

namespace cpor {

/// Plans with FF: enforced hill-climbing, then a complete best-first search. Every call runs FF in a process of its
/// own, so no state of FF outlives a search and whatever goes wrong there becomes an outcome here. Calls may overlap in
/// different threads.
class FfProcessPlanner : public ClassicalPlanner {
 public:
  /// The path of the program up-cpor-ff.
  explicit FfProcessPlanner(std::string helper_path) : helper_path_(std::move(helper_path)) {}

  /// What the deadline's poll callback throws passes through, except Interrupted, which is an outcome.
  ClassicalResult solve(const ClassicalTask& task, Deadline& deadline) override;

 private:
  std::string helper_path_;
};

}  // namespace cpor
