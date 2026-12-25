// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdexcept>
#include <string>
#include <utility>

#include "classical/classical_planner.hpp"

namespace cpor {

/// Planning stopped because the classical planner gave no plan.
struct PlanningFailure : std::runtime_error {
  PlanningFailure(ClassicalResult::Outcome why, const std::string& message)
      : std::runtime_error(message), outcome(why) {}

  ClassicalResult::Outcome outcome;
};

}  // namespace cpor
