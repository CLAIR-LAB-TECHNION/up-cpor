// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "sdr/online_planner.hpp"
#include "sdr/situation.hpp"

namespace cpor {

/// The online planner SDR (Brafman & Shani 2012, Alg. 2): gives one action at a time and learns what was observed.
/// A call that throws leaves the session as it was.
///
/// Deviation: Alg. 2 executes all actions of a plan and looks at the goal when the plan is used up. Here the goal is
/// tested before every action, and a sensing action whose outcome is known is skipped.
///
/// Deviation: a plan is dropped before an action that is not known to be applicable, as the text of §5.4 says. Alg. 2
/// l. 14 as printed drops it before one that is.
class SdrSession {
 public:
  SdrSession(OnlinePlanner planner, Belief::Ptr initial);

  /// The action to execute now, which is safe in every possible state, or nothing once the goal is known to hold.
  /// The answer stays the same until update().
  std::optional<int> next_action();

  /// Reports that the action of next_action() was executed and, for a sensing action, the observed value. Throws
  /// std::invalid_argument if there is no such action or if the observation does not fit it.
  void update(std::optional<bool> observed);

  /// The action that waits for update().
  std::optional<int> given() const { return given_; }

  const Situation& situation() const { return situation_; }

 private:
  OnlinePlanner planner_;
  Situation situation_;
  std::shared_ptr<const std::vector<int>> plan_;  // the current plan, or nothing; copies of the session share it
  std::size_t position_ = 0;                      // of its next action
  std::optional<int> given_;
};

}  // namespace cpor
