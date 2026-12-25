// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/classical_semantics.hpp"

#include <algorithm>

namespace cpor {

State initial_state(const ClassicalTask& task) {
  State state(task.facts);
  for (int fact : task.initial) state.assign({fact, true});
  return state;
}

bool all_true(const std::vector<int>& facts, const State& state) {
  return std::all_of(facts.begin(), facts.end(), [&](int fact) { return state[fact]; });
}

State progress(const ClassicalTask::Operator& op, const State& state) {
  State next = state;
  for (const ClassicalTask::Effect& effect : op.effects) {
    if (!all_true(effect.condition, state)) continue;
    for (int fact : effect.del) next.assign({fact, false});
  }
  for (const ClassicalTask::Effect& effect : op.effects) {
    if (!all_true(effect.condition, state)) continue;
    for (int fact : effect.add) next.assign({fact, true});
  }
  return next;
}

}  // namespace cpor
