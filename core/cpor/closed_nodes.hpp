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
/// Deviation: CPOR uses it for simple problems, in which hidden facts never change and no effect depends on one, so
/// that what an action does is known. Here it is asked for every action of the plan whether F(n) tells what it does to
/// the facts that the rest of the plan depends on: that it makes the literals in K true and leaves the facts in H and O
/// alone. The literals that tell so go into K, as do those that prove a precondition or a goal that is no conjunction
/// of literals. So every fact in H and O has the same value where the plan is reused as when it is observed or reasoned
/// about. If F(n) does not tell, the node is not reused, and neither are those above it.
///
/// Deviation: this follows the paper's equations 7-11 and §5.5, not Alg. 4 as printed. The printed version replaces
/// the O sets of the true child by those of the false child, so that it accepts plans that are not valid, and it
/// leaves the observed literal in K.
///
/// Deviation: §5.5 adds an observation to the sets in O if clauses of the initial formula connect it to the literal.
/// Here a conditional effect connects facts as well, because observing one of them can then tell about another. And a
/// set that both outcomes have stays without the observation, because it proves the literal either way. Without this,
/// the number of sets can double with every observation. None of it matters for whether a plan that is reused is valid.
///
/// Deviation: in equation 10, H has the observed fact only if K of a child has it. Here it always does.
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

  /// The deadline is that of all calls.
  ClosedNodes(const Problem& problem, Deadline& deadline);

  /// Records the next node of the graph: the node it was attached to (or -1) and F(n), the literals that were known
  /// when its action was chosen.
  void add(int parent, LiteralSet known);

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
    LiteralSet known;  // F
    std::optional<Requirements> closed;
  };

  /// Adds the literals of `f` to `needed` or, if it is no conjunction of literals, some of `known` that prove it. False
  /// if there are none.
  bool require(Formula f, const LiteralSet& known, LiteralSet& needed) const;
  /// The requirements of the node or the goal that follows `node`, where a sensing action shows `value`.
  std::optional<Requirements> of_successor(const Node& node, const Action& action, bool value, int successor) const;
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
