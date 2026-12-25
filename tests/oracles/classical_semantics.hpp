// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "classical/classical_task.hpp"
#include "model/state.hpp"

namespace cpor {

State initial_state(const ClassicalTask& task);

/// Whether all of `facts`, a condition or a goal, are true in `state`.
bool all_true(const std::vector<int>& facts, const State& state);

/// The state that an operator leads to; its precondition is not looked at.
State progress(const ClassicalTask::Operator& op, const State& state);

}  // namespace cpor
