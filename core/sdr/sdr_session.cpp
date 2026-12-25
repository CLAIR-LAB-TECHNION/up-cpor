// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/sdr_session.hpp"

#include <stdexcept>
#include <utility>
#include <vector>

namespace cpor {

SdrSession::SdrSession(OnlinePlanner planner, Belief::Ptr initial)
    : planner_(std::move(planner)), situation_(start(std::move(initial))) {}

std::optional<int> SdrSession::next_action() {
  if (given_) return given_;
  const Problem& problem = planner_.problem();
  if (situation_.knows(problem, problem.goal)) return std::nullopt;

  Situation situation = situation_;
  std::optional<std::deque<int>> plan = plan_;
  std::optional<int> given;
  while (!given) {
    planner_.run().deadline.check();
    if (!plan) {
      const std::vector<int> actions = planner_.plan(situation);
      plan.emplace(actions.begin(), actions.end());
    }
    if (plan->empty()) {
      planner_.reaches_goal(situation);  // it does not: adds the witness for the next plan
      plan.reset();
      continue;
    }
    const Action& action = problem.actions[plan->front()];
    if (action.observed && situation.knows_value(problem, *action.observed)) {
      plan->pop_front();
    } else if (!planner_.is_safe(situation, plan->front())) {
      plan.reset();
    } else {
      given = plan->front();
      plan->pop_front();
    }
  }
  planner_.run().trace.emit(TraceLevel::Branches, "action", {{"action", problem.actions[*given].name}});
  given_ = given;
  situation_ = std::move(situation);
  plan_ = std::move(plan);
  return given_;
}

void SdrSession::update(std::optional<bool> observed) {
  if (!given_) throw std::invalid_argument("there is no action whose outcome is awaited");
  const Problem& problem = planner_.problem();
  const std::optional<int> sensed = problem.actions[*given_].observed;
  if (sensed.has_value() != observed.has_value()) {
    throw std::invalid_argument(sensed ? "the outcome of a sensing action is missing"
                                       : "an action that senses nothing has no outcome");
  }
  Situation next = sensed ? situation_.after(Literal(*sensed, *observed)) : situation_.after(problem, *given_);
  const bool is_surprise = next.sample.empty();
  if (sensed) {
    planner_.run().trace.emit(
        is_surprise ? TraceLevel::Plans : TraceLevel::Branches, "observation",
        {{"literal", text(problem, problem.formulas, Literal(*sensed, *observed))}, {"as_planned", !is_surprise}});
  }
  situation_ = std::move(next);
  if (is_surprise) plan_.reset();
  given_.reset();
}

}  // namespace cpor
