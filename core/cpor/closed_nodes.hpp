// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "belief/belief.hpp"
#include "cpor/plan_graph.hpp"
#include "model/problem.hpp"
#include "sdr/situation.hpp"
#include "util/deadline.hpp"

namespace cpor {

/// Finds a finished part of the plan graph that also solves another node (CPOR §5.4-5.6, Algs. 3 and 4).
///
/// It applies to problems without conditional effects whose preconditions and goal are conjunctions of literals.
/// CPOR calls a problem simple if hidden facts never change. That is more than is needed: here an action may set
/// a hidden fact unconditionally. From then on the fact is known in every context, so it is in F of every later
/// node and in no H or O set above the action; and K drops it, because the action establishes it. So every fact
/// in H and O has the same value where the plan is reused as when it is observed or reasoned about.
///
/// Deviation: this follows the paper's equations 7-11 and §5.5, not Alg. 4 as printed. The printed version replaces
/// the O sets of the true child by those of the false child, so that it accepts plans that are not valid, and it
/// leaves the observed literal in K.
class ClosedNodes {
 public:
  /// O: for a literal that the plan reasons about, the sets of observations each of which must prove it.
  using Proofs = std::map<Literal, std::vector<std::vector<Literal>>>;

  /// What a finished plan needs to be valid in another belief.
  struct Requirements {
    LiteralSet known;                            // K: literals that must be known
    std::vector<int> hidden;                     // H: facts that the plan learns, in ascending order
    std::shared_ptr<const Proofs> observations;  // shared with the next node unless the action is a sensing one
  };

  static bool applies_to(const Problem& problem);

  /// The deadline is that of all calls.
  ClosedNodes(const Problem& problem, Deadline& deadline);

  /// Records a new node of the graph, the node it was attached to (or -1) and F(n), the literals that were known
  /// when its action was chosen. Nodes are added in the order of their numbers.
  void add(int node, int parent, LiteralSet known);

  /// A successor of `node` was finished: closes the node, and then its ancestors, as far as all successors are
  /// closed.
  void successor_closed(const PlanGraph& graph, int node);

  /// The first closed node whose plan is valid in the situation.
  std::optional<int> find(const Situation& situation) const;

  /// Nothing while the node is not closed.
  const std::optional<Requirements>& requirements(int node) const { return nodes_[node].closed; }

 private:
  struct Node {
    int parent;
    LiteralSet known;  // F
    std::optional<Requirements> closed;
  };

  std::vector<Literal> literals_of(Formula conjunction) const;
  const Requirements& of_successor(int successor) const;
  bool is_closed(int successor) const;
  Requirements after_action(const Action& action, const Requirements& next) const;
  Requirements after_sensing(const Node& node, const Action& action, const Requirements& if_false,
                             const Requirements& if_true) const;
  bool is_served_by(const Situation& situation, const LiteralSet& known, const Requirements& needs) const;

  const Problem& problem_;
  Deadline& deadline_;
  Requirements goal_;
  std::vector<int> component_;  // facts with equal numbers are connected by initial constraints
  std::vector<Node> nodes_;
  std::vector<int> closed_;  // in the order of closing
};

}  // namespace cpor
