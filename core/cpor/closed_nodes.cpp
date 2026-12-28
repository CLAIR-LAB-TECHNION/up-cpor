// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/closed_nodes.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <set>
#include <utility>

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

/// Gives facts the same number if what is learned about one can tell something about the other: if a clause of the
/// initial formula has both, or if an effect on one depends on the other while that can be hidden.
std::vector<int> connected_facts(const Problem& problem, Deadline& deadline) {
  const FormulaPool& formulas = problem.formulas;
  // The facts and, numbered after them, the compound parts of conditions, each with what depends on it.
  std::vector<std::vector<int>> dependents(problem.facts());
  std::map<Formula, int> number_of;
  std::vector<Formula> compounds;
  const auto depends = [&](int dependent, Formula on) {
    if (formulas.kind(on) == FormulaPool::Kind::Constant) return;
    int number = static_cast<int>(dependents.size());
    if (formulas.kind(on) == FormulaPool::Kind::Literal) {
      number = formulas.literal(on).fact();
    } else if (const auto [entry, is_new] = number_of.try_emplace(std::min(on, ~on), number); is_new) {
      dependents.emplace_back();
      compounds.push_back(on);
    } else {
      number = entry->second;
    }
    dependents[number].push_back(dependent);
  };
  for (const Action& action : problem.actions) {
    deadline.check();
    for (const auto& [fact, add, del] : action.writes) {
      for (Formula condition : {add, del}) depends(fact, condition);
    }
  }
  for (std::size_t i = 0; i < compounds.size(); ++i) {
    deadline.check();
    for (Formula part : formulas.parts(compounds[i])) depends(problem.facts() + static_cast<int>(i), part);
  }

  std::vector<int> parent(dependents.size());
  std::iota(parent.begin(), parent.end(), 0);
  const auto find = [&](int element) {
    while (parent[element] != element) element = parent[element] = parent[parent[element]];
    return element;
  };
  const auto connect = [&](int element, int other) { parent[find(element)] = find(other); };
  for (Formula constraint : problem.initial.constraints) {
    deadline.check();
    for (Formula part : formulas.conjuncts(constraint)) {
      const std::vector<int> facts = formulas.facts_of(part);
      for (int fact : facts) connect(fact, facts.front());
    }
  }
  for (const std::vector<Literal>& oneof : problem.initial.oneofs) {
    deadline.check();
    for (Literal l : oneof) connect(l.fact(), oneof.front().fact());
  }

  std::vector<bool> can_be_hidden(dependents.size());
  std::vector<int> open;
  const auto hide = [&](int element) {
    if (!can_be_hidden[element]) open.push_back(element);
    can_be_hidden[element] = true;
  };
  for (int fact = 0; fact < problem.facts(); ++fact) {
    if (problem.is_hidden(fact)) hide(fact);
  }
  while (!open.empty()) {
    deadline.check();
    const int element = open.back();
    open.pop_back();
    for (int dependent : dependents[element]) {
      connect(dependent, element);
      hide(dependent);
    }
  }
  std::vector<int> result(problem.facts());
  for (int fact = 0; fact < problem.facts(); ++fact) result[fact] = find(fact);
  return result;
}

}  // namespace

ClosedNodes::ClosedNodes(const Problem& problem, Deadline& deadline)
    : problem_(problem), deadline_(deadline), component_(connected_facts(problem, deadline)) {}

void ClosedNodes::add(int parent, LiteralSet known) { nodes_.push_back({parent, std::move(known), {}, std::nullopt}); }

void ClosedNodes::goal_reached(const PlanGraph& graph, int node, int value, const LiteralSet& known) {
  LiteralSet needed(problem_.facts());
  if (require(problem_.goal, known, needed)) nodes_[node].goal[value] = std::move(needed);
  successor_closed(graph, node);
}

void ClosedNodes::successor_closed(const PlanGraph& graph, int node) {
  for (int n = node; n >= 0; n = nodes_[n].parent) {
    deadline_.check();
    const Action& action = problem_.actions[graph.nodes[n].action];
    const auto after = [&](int value) { return of_successor(nodes_[n], value, graph.nodes[n].next[value]); };
    nodes_[n].closed = action.observed ? after_sensing(nodes_[n], action, after(0), after(1))
                                       : after_action(nodes_[n], action, after(0));
    if (!nodes_[n].closed) return;
    closed_.push_back(n);
  }
}

bool ClosedNodes::require(Formula f, const LiteralSet& known, LiteralSet& needed) const {
  const std::optional<std::vector<Literal>> literals = problem_.formulas.as_literals(f);
  if (!literals) return problem_.formulas.prove(f, known, needed);
  for (Literal l : *literals) needed.insert(l);
  return true;
}

std::optional<ClosedNodes::Requirements> ClosedNodes::of_successor(const Node& node, int value, int successor) const {
  if (successor == PlanGraph::kOpen) return std::nullopt;
  if (successor != PlanGraph::kGoal) return nodes_[successor].closed;
  if (!node.goal[value]) return std::nullopt;
  return Requirements{*node.goal[value], {}, std::make_shared<Proofs>()};
}

/// CPOR eq. 7 and 9.
std::optional<ClosedNodes::Requirements> ClosedNodes::after_action(const Node& node, const Action& action,
                                                                   const std::optional<Requirements>& next) const {
  if (!next) return std::nullopt;
  Requirements result = *next;
  for (const Write& write : action.writes) {
    result.known.erase({write.fact, true});
    result.known.erase({write.fact, false});
  }
  std::map<Formula, bool> proved;  // many effects can have the same condition
  const auto known = [&](Formula f) {
    const auto [entry, is_new] = proved.try_emplace(f);
    if (is_new) entry->second = problem_.formulas.prove(f, node.known, result.known);
    return entry->second;
  };
  for (const auto& [fact, add, del] : action.writes) {
    deadline_.check();
    const Literal p(fact, true);
    const bool is_hidden = std::binary_search(next->hidden.begin(), next->hidden.end(), fact);
    if (next->known.contains(p) && !(known(add) || (known(~del) && known(p)))) return std::nullopt;
    if (next->known.contains(~p) && !(known(~add) && (known(del) || known(~p)))) return std::nullopt;
    if (is_hidden && !(known(~add) && known(~del))) return std::nullopt;
  }
  if (!require(action.precondition, node.known, result.known)) return std::nullopt;
  return result;
}

/// CPOR eq. 10 and 11, and the observation sets of §5.5.
std::optional<ClosedNodes::Requirements> ClosedNodes::after_sensing(const Node& node, const Action& action,
                                                                    const std::optional<Requirements>& if_false,
                                                                    const std::optional<Requirements>& if_true) const {
  if (!if_false || !if_true) return std::nullopt;
  Requirements result{LiteralSet(problem_.facts()), {}, {}};
  std::set<int> hidden{*action.observed};
  Proofs proofs;
  for (bool value : {false, true}) {
    const Requirements& next = value ? *if_true : *if_false;
    const Proofs& other = *(value ? *if_false : *if_true).observations;
    const Literal observed(*action.observed, value);
    const auto relevant = [&](Literal l) { return component_[l.fact()] == component_[observed.fact()]; };
    hidden.insert(next.hidden.begin(), next.hidden.end());
    for (const auto& [literal, sets] : *next.observations) {
      const auto by_other = other.find(literal);
      for (Observations set : sets) {
        deadline_.check();
        if (by_other != other.end() && std::binary_search(by_other->second.begin(), by_other->second.end(), set)) {
          if (value) proofs[literal].push_back(std::move(set));  // proves the literal either way
        } else if (relevant(literal)) {
          set.insert(std::upper_bound(set.begin(), set.end(), observed), observed);
          proofs[literal].push_back(std::move(set));
        } else if (by_other == other.end()) {
          proofs[literal].push_back(std::move(set));  // no other set of the same child is a part of it
        } else {
          add_minimal(proofs[literal], std::move(set));
        }
      }
    }
    for (Literal l : next.known.literals()) {
      if (l == observed) continue;
      if (l == ~observed) return std::nullopt;  // the plan fails there unless the outcome is impossible
      if (node.known.contains(l)) {
        result.known.insert(l);
      } else {  // it follows from the observation
        hidden.insert(l.fact());
        add_minimal(proofs[l], {observed});
      }
    }
  }
  for (auto& [literal, sets] : proofs) std::sort(sets.begin(), sets.end());
  if (!require(action.precondition, node.known, result.known)) return std::nullopt;
  result.hidden.assign(hidden.begin(), hidden.end());
  result.observations = std::make_shared<Proofs>(std::move(proofs));
  return result;
}

std::optional<int> ClosedNodes::find(const Situation& situation) const {
  deadline_.check();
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
