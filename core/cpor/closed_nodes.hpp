// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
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
/// Deviation: CPOR does this only for simple problems, in which a hidden fact does not change before it is revealed and
/// no effect depends on one. Here F(n) has to prove, for every action of the plan, that it makes or leaves true the
/// literals in K that the rest of the plan has, and that it leaves alone the facts in H, which include those in O. The
/// literals of F(n) that prove this go into K, as do those that prove a precondition or a goal with a disjunction. If
/// there is no proof, neither this node nor those above it are reused.
///
/// Deviation: Alg. 4 as printed keeps only the sets in O of one child, leaves the observed literal in K, and takes all
/// literals that an observation teaches. Here the sets of both children count (§5.5), the observed literal leaves K
/// (eq. 11), and so do the literals that the observation teaches, which are in H and O if the plan needs them. A plan
/// that needs the opposite of what it observes is not reused.
///
/// Deviation: equation 10 puts the observed fact into H if K of a child has it, and does not say what holds otherwise.
/// Here H always has it, because an action before the observation must leave it alone.
///
/// Deviation: §5.5 adds an observation to the sets in O if clauses of the initial formula connect it to the literal.
/// Here an effect connects facts as well, if its condition can depend on something hidden. A set that both outcomes
/// have stays without the observation, and a set that contains another one is dropped; neither changes an answer.
class ClosedNodes {
 public:
  /// O: for a literal that the plan reasons about, the sets of observations each of which must prove it, in ascending
  /// order.
  using Proofs = std::map<Literal, std::vector<std::vector<Literal>>>;

  /// What a finished plan needs to be valid in another belief.
  struct Requirements {
    LiteralSet known;                            // K: literals that must be known
    std::vector<int> hidden;                     // H: facts that the plan learns, in ascending order
    std::shared_ptr<const Proofs> observations;  // shared with the next node unless the action is a sensing one
  };

  /// The deadline is that of all calls.
  ClosedNodes(const Problem& problem, Deadline& deadline);

  /// Records the next node of the graph: the node it was attached to (or -1) and F(n), the literals that were known
  /// when its action was chosen.
  void add(int parent, LiteralSet known);

  /// The goal is reached after `node`, where a sensing action shows `value`, and `known` is F there. Closes nodes as
  /// successor_closed() does.
  void goal_reached(const PlanGraph& graph, int node, int value, const LiteralSet& known);

  /// A successor of `node` was finished: closes the node, and then its ancestors, as far as all successors are closed
  /// and their requirements are known.
  void successor_closed(const PlanGraph& graph, int node);

  /// The first closed node whose plan is valid in the situation.
  std::optional<int> find(const Situation& situation) const;

  /// Nothing while the node is not closed or if it cannot be reused.
  const std::optional<Requirements>& requirements(int node) const { return nodes_.at(node).closed; }

 private:
  struct Node {
    int parent;
    LiteralSet known;                               // F
    std::array<std::optional<LiteralSet>, 2> goal;  // K of the goals that follow (CPOR eq. 6)
    std::optional<Requirements> closed;
  };

  /// Adds the literals of `f` to `needed` or, if it is no conjunction of literals, some of `known` that prove it. False
  /// if there are none.
  bool require(Formula f, const LiteralSet& known, LiteralSet& needed) const;
  /// The requirements of the node or the goal that follows `node`, where a sensing action shows `value`.
  std::optional<Requirements> of_successor(const Node& node, int value, int successor) const;
  std::optional<Requirements> after_action(const Node& node, const Action& action,
                                           const std::optional<Requirements>& next) const;
  std::optional<Requirements> after_sensing(const Node& node, const Action& action,
                                            const std::optional<Requirements>& if_false,
                                            const std::optional<Requirements>& if_true) const;
  bool is_served_by(const Situation& situation, const LiteralSet& known, const Requirements& needs) const;

  const Problem& problem_;
  Deadline& deadline_;
  std::vector<int> component_;  // facts with equal numbers are connected by initial constraints or by effects
  std::vector<Node> nodes_;
  std::vector<int> closed_;  // in the order of closing
};

}  // namespace cpor
