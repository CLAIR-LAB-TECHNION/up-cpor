// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/planning.hpp"

#include <stdexcept>

#include "belief/regression_belief.hpp"
#include "model/transition.hpp"

namespace cpor {

Deadline step_limit() {
  const auto count = [steps = 0]() mutable {
    if (++steps > 100'000) throw std::logic_error("the planner does not come to an end");
  };
  return Deadline(count, Deadline::Clock::duration::zero());
}

Belief::Ptr belief_of(const Setup& setup, bool exact) {
  if (exact) return setup.belief;
  return std::make_shared<RegressionBelief>(setup.problem, setup.run);
}

std::string first_flaw(const Problem& problem, const PlanGraph& graph) {
  const auto shared = std::make_shared<Problem>(problem);
  const ExplicitBelief belief(shared, 10000, std::make_shared<Run>());
  for (const World& world : belief.worlds()) {
    State state = world.initial;
    int node = graph.root;
    for (std::size_t steps = 0; node != PlanGraph::kGoal; ++steps) {
      if (node == PlanGraph::kOpen) return "an open node is reached";
      if (steps > graph.nodes.size()) return "the graph has a cycle";
      const Action& action = problem.actions[graph.nodes[node].action];
      if (!holds(problem.formulas, action.precondition, state)) return action.name + " is not applicable";
      node = graph.nodes[node].next[action.observed && state[*action.observed]];
      state = progress(problem.formulas, action, state);
    }
    if (!holds(problem.formulas, problem.goal, state)) return "the goal is not reached";
  }
  return "";
}

}  // namespace cpor
