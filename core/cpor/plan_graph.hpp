// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <vector>

namespace cpor {

/// A contingent plan. Nodes may share successors, but there is no cycle.
struct PlanGraph {
  static constexpr int kGoal = -1;  // the goal is known to hold: nothing to do
  static constexpr int kOpen = -2;  // not planned yet; only in a graph whose construction was stopped

  struct Node {
    int action;
    /// The node to continue with: next[0] after an action that changes facts, next[v] after observing the value v.
    std::array<int, 2> next{kOpen, kOpen};
  };

  std::vector<Node> nodes;
  int root = kOpen;
};

}  // namespace cpor
