// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/checked_planner.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "model/state.hpp"
#include "oracles/classical_semantics.hpp"

namespace cpor {

namespace {

std::string describe(const std::vector<int>& plan) {
  std::string text = "the plan";
  for (int op : plan) text += " " + std::to_string(op);
  return text;
}

void carry_out(const ClassicalTask& task, const std::vector<int>& plan) {
  State state = initial_state(task);
  for (std::size_t step = 0; step < plan.size(); ++step) {
    const std::string where = " at step " + std::to_string(step) + " of " + describe(plan);
    const int op = plan[step];
    if (op < 0 || op >= static_cast<int>(task.operators.size())) {
      throw std::logic_error("there is no operator " + std::to_string(op) + where);
    }
    if (!all_true(task.operators[op].precondition, state)) {
      throw std::logic_error("the precondition of operator " + std::to_string(op) + " is false" + where);
    }
    state = progress(task.operators[op], state);
  }
  if (!all_true(task.goal, state)) throw std::logic_error("the goal is false after " + describe(plan));
}

}  // namespace

CheckedPlanner::CheckedPlanner(std::shared_ptr<ClassicalPlanner> planner, std::shared_ptr<ClassicalPlanner> oracle)
    : planner_(std::move(planner)), oracle_(std::move(oracle)) {}

ClassicalResult CheckedPlanner::solve(const ClassicalTask& task, Deadline& deadline) {
  ClassicalResult result = planner_->solve(task, deadline);
  if (result.outcome == ClassicalResult::Outcome::Plan) carry_out(task, result.plan);
  if (result.outcome == ClassicalResult::Outcome::Exhausted) {
    const ClassicalResult expected = oracle_->solve(task, deadline);
    if (expected.outcome == ClassicalResult::Outcome::Plan) {
      throw std::logic_error("the planner found that there is no plan, but the oracle found " +
                             describe(expected.plan));
    }
  }
  return result;
}

}  // namespace cpor
