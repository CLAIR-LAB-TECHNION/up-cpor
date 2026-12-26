// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/closed_nodes.hpp"

#include <algorithm>
#include <numeric>
#include <set>
#include <utility>

#include "model/transition.hpp"

namespace cpor {

namespace {

using Observations = std::vector<Literal>;  // in ascending order

/// Adds a set unless one of its subsets is there, and drops its supersets: what fewer observations prove, more
/// prove as well.
void add_minimal(std::vector<Observations>& sets, Observations added) {
  const auto within = [](const Observations& small, const Observations& large) {
    return std::includes(large.begin(), large.end(), small.begin(), small.end());
  };
  if (std::any_of(sets.begin(), sets.end(), [&](const Observations& set) { return within(set, added); })) return;
  sets.erase(std::remove_if(sets.begin(), sets.end(), [&](const Observations& set) { return within(added, set); }),
             sets.end());
  sets.push_back(std::move(added));
}

/// Gives the facts of each group a common number.
std::vector<int> components(int facts, const std::vector<std::vector<int>>& groups) {
  std::vector<int> parent(facts);
  std::iota(parent.begin(), parent.end(), 0);
  const auto find = [&](int fact) {
    while (parent[fact] != fact) fact = parent[fact] = parent[parent[fact]];
    return fact;
  };
  for (const std::vector<int>& group : groups) {
    for (int fact : group) parent[find(fact)] = find(group.front());
  }
  std::vector<int> result(facts);
  for (int fact = 0; fact < facts; ++fact) result[fact] = find(fact);
  return result;
}

}  // namespace

bool ClosedNodes::applies_to(const Problem& problem) {
  const auto unconditional = [](const Write& write) {
    const auto constant = [](Formula f) { return f == Formula(true) || f == Formula(false); };
    return constant(write.add) && constant(write.del);
  };
  return problem.formulas.as_literals(problem.goal) &&
         std::all_of(problem.actions.begin(), problem.actions.end(), [&](const Action& action) {
           return problem.formulas.as_literals(action.precondition) &&
                  std::all_of(action.writes.begin(), action.writes.end(), unconditional);
         });
}

ClosedNodes::ClosedNodes(const Problem& problem, Deadline& deadline)
    : problem_(problem), deadline_(deadline), goal_{LiteralSet(problem.facts()), {}, std::make_shared<Proofs>()} {
  for (Literal l : literals_of(problem.goal)) goal_.known.insert(l);
  std::vector<std::vector<int>> groups;
  for (Formula constraint : problem.initial.constraints) groups.push_back(problem.formulas.facts_of(constraint));
  for (const std::vector<Literal>& oneof : problem.initial.oneofs) {
    std::vector<int>& group = groups.emplace_back();
    for (Literal l : oneof) group.push_back(l.fact());
  }
  component_ = components(problem.facts(), groups);
}

std::vector<Literal> ClosedNodes::literals_of(Formula conjunction) const {
  return *problem_.formulas.as_literals(conjunction);
}

void ClosedNodes::add(int node, int parent, LiteralSet known) {
  nodes_.resize(node);
  nodes_.push_back({parent, std::move(known), std::nullopt});
}

bool ClosedNodes::is_closed(int successor) const {
  return successor == PlanGraph::kGoal || (successor != PlanGraph::kOpen && nodes_[successor].closed);
}

const ClosedNodes::Requirements& ClosedNodes::of_successor(int successor) const {
  return successor == PlanGraph::kGoal ? goal_ : *nodes_[successor].closed;
}

void ClosedNodes::successor_closed(const PlanGraph& graph, int node) {
  for (int n = node; n >= 0; n = nodes_[n].parent) {
    deadline_.check();
    const Action& action = problem_.actions[graph.nodes[n].action];
    const auto [first, second] = graph.nodes[n].next;
    if (!is_closed(first) || (action.observed && !is_closed(second))) return;
    nodes_[n].closed = action.observed ? after_sensing(nodes_[n], action, of_successor(first), of_successor(second))
                                       : after_action(action, of_successor(first));
    closed_.push_back(n);
  }
}

/// CPOR eq. 7 and 9.
ClosedNodes::Requirements ClosedNodes::after_action(const Action& action, const Requirements& next) const {
  Requirements result = next;
  for (const Write& write : action.writes) result.known.erase({write.fact, write.add == Formula(true)});
  for (Literal l : literals_of(action.precondition)) result.known.insert(l);
  return result;
}

/// CPOR eq. 10 and 11, and the observation sets of §5.5.
ClosedNodes::Requirements ClosedNodes::after_sensing(const Node& node, const Action& action,
                                                     const Requirements& if_false, const Requirements& if_true) const {
  Requirements result{LiteralSet(problem_.facts()), {}, {}};
  std::set<int> hidden{*action.observed};
  Proofs proofs;
  for (bool value : {false, true}) {
    const Requirements& next = value ? if_true : if_false;
    const Literal observed(*action.observed, value);
    const auto relevant = [&](Literal l) { return component_[l.fact()] == component_[observed.fact()]; };
    hidden.insert(next.hidden.begin(), next.hidden.end());
    for (const auto& [literal, sets] : *next.observations) {
      for (Observations set : sets) {
        deadline_.check();
        if (relevant(literal)) {  // no such set contains another one: they were minimal, or have opposite observations
          set.insert(std::upper_bound(set.begin(), set.end(), observed), observed);
          proofs[literal].push_back(std::move(set));
        } else {
          add_minimal(proofs[literal], std::move(set));
        }
      }
    }
    for (Literal l : next.known.literals()) {
      if (l.fact() == observed.fact()) continue;
      if (node.known.contains(l)) {
        result.known.insert(l);
      } else {  // it follows from the observation
        hidden.insert(l.fact());
        add_minimal(proofs[l], {observed});
      }
    }
  }
  for (Literal l : literals_of(action.precondition)) result.known.insert(l);
  result.hidden.assign(hidden.begin(), hidden.end());
  result.observations = std::make_shared<Proofs>(std::move(proofs));
  return result;
}

std::optional<int> ClosedNodes::find(const Situation& situation) const {
  const LiteralSet known = situation.belief->known();
  for (int node : closed_) {
    if (is_served_by(situation, known, *nodes_[node].closed)) return node;
  }
  return std::nullopt;
}

bool ClosedNodes::is_served_by(const Situation& situation, const LiteralSet& known, const Requirements& needs) const {
  if (!needs.known.is_subset_of(known)) return false;
  for (int fact : needs.hidden) {
    if (known.contains({fact, true}) || known.contains({fact, false})) return false;
  }
  for (const auto& [literal, sets] : *needs.observations) {
    for (const Observations& set : sets) {
      if (!situation.knows(problem_, literal, set)) return false;
    }
  }
  return true;
}

}  // namespace cpor
