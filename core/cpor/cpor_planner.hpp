// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <vector>

#include "cpor/closed_nodes.hpp"
#include "cpor/plan_graph.hpp"
#include "sdr/online_planner.hpp"
#include "sdr/situation.hpp"

namespace cpor {

/// The offline planner CPOR (Maliah, Komarnitski & Shani 2022, Alg. 2): builds a plan graph by simulating the
/// online planner on every observation.
///
/// Deviation: Alg. 2 looks for a closed node only when it takes a node from the stack. Here every node is tested, also
/// those within a plan, which makes the graphs smaller. And when a closed node takes the place of a node, Alg. 2
/// updates the replaced node; here its parent is updated, because otherwise its ancestors would never close.
class CporPlanner {
 public:
  struct Options {
    /// After a sensing action, go on with the plan at the child that s' predicts instead of planning there again.
    bool continue_plan = false;
    /// Look for finished parts of the graph that solve a node, if ClosedNodes applies to the problem.
    bool reuse = true;
  };

  CporPlanner(OnlinePlanner planner, Belief::Ptr initial, Options options);

  /// Builds the whole graph. If it throws, graph() is what was built until then.
  void solve();

  const PlanGraph& graph() const { return graph_; }

  /// What the plan from a node on needs to be reused, or nothing if the node is not finished or reuse is off.
  const ClosedNodes::Requirements* requirements(int node) const {
    return closed_ && closed_->requirements(node) ? &*closed_->requirements(node) : nullptr;
  }

 private:
  /// The place in the graph where a node is to be attached: next[value] of a node, or the root.
  struct Edge {
    int node;
    int value;
  };
  struct OpenNode {
    Edge edge;
    Situation situation;
  };

  int& target(Edge edge);
  Edge add_node(const OpenNode& open, int action);
  bool close(const OpenNode& open);
  std::optional<int> find_closed(const Situation& situation);
  void expand(OpenNode open);

  OnlinePlanner planner_;
  Options options_;
  PlanGraph graph_;
  std::vector<OpenNode> stack_;
  std::optional<ClosedNodes> closed_;
};

}  // namespace cpor
