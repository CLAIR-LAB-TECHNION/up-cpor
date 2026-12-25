// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

namespace cpor {

/// A classical planning task over numbered facts. Conditions are conjunctions of facts that must be true.
struct ClassicalTask {
  /// Effects that happen if all facts of `condition` are true before the operator. A fact that an operator both
  /// deletes and adds is true afterwards.
  struct Effect {
    std::vector<int> condition;
    std::vector<int> add;
    std::vector<int> del;
  };
  struct Operator {
    std::vector<int> precondition;
    std::vector<Effect> effects;
  };

  int facts = 0;
  std::vector<int> initial;  // the facts that are true; the others are false
  std::vector<int> goal;
  std::vector<Operator> operators;
};

}  // namespace cpor
