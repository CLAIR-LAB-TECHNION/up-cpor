// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/problem.hpp"

namespace cpor {

/// What a problem's belief space says about it.
struct BeliefSpace {
  bool solvable;       // there is a contingent plan
  bool dead_end_free;  // every belief that can be reached has one
};

/// Explores every belief that is reachable by applicable actions and possible observations. Small problems only.
BeliefSpace explore_beliefs(const Problem& problem);

}  // namespace cpor
