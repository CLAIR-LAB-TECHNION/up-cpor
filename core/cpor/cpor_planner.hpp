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
/// Deviation: Alg. 2 plans again at both children of a sensing action. Here the plan goes on at the child that s'
/// predicts, and only the other child is planned for.
///
/// Deviation: Alg. 2 looks for a closed node only when it takes a node from the stack, and for the goal then and at the
/// end of a plan. Here every node is tested for both, also those within a plan. And when a closed node takes the place
/// of a node, Alg. 2 updates the replaced node; here its parent is updated, because otherwise its ancestors would never
/// close.
///
/// Deviation: Alg. 2 branches at every sensing action. Here one whose outcome is known is skipped.
///
/// Deviation: Alg. 2 puts a node back on the stack only where a precondition is not known. Here a node where a plan
/// ends and the goal is not known is put back as well; Alg. 2 would leave it unfinished.
class CporPlanner {
 public:
  /// With `reuse`, looks for finished parts of the graph that solve a node.
  CporPlanner(OnlinePlanner planner, Belief::Ptr initial, bool reuse = true);

  /// Builds the whole graph; every call starts anew. If it throws, graph() is what was built until then.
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
  std::optional<int> find_closed(const OpenNode& open);
  void expand(OpenNode open);

  OnlinePlanner planner_;
  Situation initial_;
  bool reuse_;
  PlanGraph graph_;
  std::vector<OpenNode> stack_;
  std::optional<ClosedNodes> closed_;
};

}  // namespace cpor
