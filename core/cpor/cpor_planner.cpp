// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/cpor_planner.hpp"

#include <cstdint>
#include <string>
#include <utility>

#include "sdr/planning_failure.hpp"
#include "util/narrow.hpp"

namespace cpor {

namespace {
constexpr int kRoot = -1;
}

CporPlanner::CporPlanner(OnlinePlanner planner, Belief::Ptr initial, bool reuse)
    : planner_(std::move(planner)), initial_(start(std::move(initial))), reuse_(reuse) {}

int& CporPlanner::target(Edge edge) {
  return edge.node == kRoot ? graph_.root : graph_.nodes[edge.node].next[edge.value];
}

CporPlanner::Edge CporPlanner::add_node(const OpenNode& open, int action) {
  const int node = narrow<int>(graph_.nodes.size());
  graph_.nodes.push_back({action});
  target(open.edge) = node;
  if (closed_) closed_->add(open.edge.node, open.situation.belief->known());
  return {node, 0};
}

void CporPlanner::solve() {
  graph_ = {};
  stack_ = {OpenNode{{kRoot, 0}, initial_}};
  if (reuse_) closed_.emplace(planner_.problem(), planner_.run().deadline);
  while (!stack_.empty()) {
    planner_.run().deadline.check();
    OpenNode open = std::move(stack_.back());
    stack_.pop_back();
    expand(std::move(open));
  }
}

/// Whether nothing is left to plan at a node: the goal is known, or a finished part of the graph solves it.
bool CporPlanner::close(const OpenNode& open) {
  const Problem& problem = planner_.problem();
  const auto [node, value] = open.edge;
  if (open.situation.knows(problem, problem.goal)) {
    target(open.edge) = PlanGraph::kGoal;
    if (closed_ && node != kRoot) closed_->goal_reached(graph_, node, value, open.situation.belief->known());
    return true;
  }
  const std::optional<int> closed = find_closed(open);
  if (!closed) return false;
  target(open.edge) = *closed;
  closed_->successor_closed(graph_, node);
  return true;
}

std::optional<int> CporPlanner::find_closed(const OpenNode& open) {
  if (!closed_) return std::nullopt;
  Run& run = planner_.run();
  const ScopedTimer timer(run.metrics, "reuse_test");
  const std::optional<int> closed = closed_->find(open.situation);
  if (closed) {
    ++run.metrics.counts["reuse"];
    run.trace.emit(TraceLevel::Branches, "reuse",
                   {{"node", std::int64_t{*closed}}, {"after", std::int64_t{open.edge.node}}});
  }
  return closed;
}

void CporPlanner::expand(OpenNode open) {
  const Problem& problem = planner_.problem();
  if (close(open)) return;
  std::vector<int> plan;
  try {
    plan = planner_.plan(open.situation);
  } catch (const PlanningFailure& failure) {
    const int node = open.edge.node;
    const std::string where = node == kRoot ? "at the start"
                                            : "after node " + std::to_string(node) + " (" +
                                                  problem.actions[graph_.nodes[node].action].name + ")";
    throw PlanningFailure(failure.outcome, where + ": " + failure.what());
  }

  for (int action : plan) {
    const std::optional<int> observed = problem.actions[action].observed;
    // The value of the observed fact follows from what is known, so there is nothing to observe or to branch on.
    if (observed && open.situation.knows_value(problem, *observed)) continue;
    if (!planner_.is_safe(open.situation, action)) {
      stack_.push_back(std::move(open));
      return;
    }
    const Edge after = add_node(open, action);
    if (!observed) {
      open = {after, open.situation.after(problem, action)};
    } else {
      planner_.run().trace.emit(TraceLevel::Branches, "branch",
                                {{"node", std::int64_t{after.node}}, {"action", problem.actions[action].name}});
      std::array<OpenNode, 2> children{OpenNode{{after.node, 0}, open.situation.after(Literal(*observed, false))},
                                       OpenNode{{after.node, 1}, open.situation.after(Literal(*observed, true))}};
      const int predicted = children[0].situation.sample.empty() ? 1 : 0;
      stack_.push_back(std::move(children[1 - predicted]));
      open = std::move(children[predicted]);
    }
    if (close(open)) return;
  }
  planner_.reaches_goal(open.situation);  // it does not: adds the witness for the next attempt
  stack_.push_back(std::move(open));
}

}  // namespace cpor
