// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

namespace cpor {

/// A contingent plan. Nodes may share children, but there is no cycle.
struct PlanGraph {
  static constexpr int kNone = -1;

  struct Node {
    int action = kNone;   // kNone where the goal holds
    int next = kNone;     // after an action that changes facts
    int if_true = kNone;  // after a sensing action, by the observed value
    int if_false = kNone;
  };

  std::vector<Node> nodes;
  int root = kNone;
};

}  // namespace cpor
