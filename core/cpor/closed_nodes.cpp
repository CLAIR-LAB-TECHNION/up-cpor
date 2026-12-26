// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpor/closed_nodes.hpp"

#include <algorithm>
#include <iterator>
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

/// Adds literals of `known` that prove `f` to `proof`: every part of a conjunction and one part of a disjunction. False
/// if they do not prove it.
bool prove(const FormulaPool& formulas, Formula f, const LiteralSet& known, LiteralSet& proof) {
  const auto is_true = [&](Formula g) {
    return formulas.evaluate(g, [&](int fact) { return known.value(fact); }) == true;
  };
  if (!is_true(f)) return false;
  std::set<Formula> used{f};
  for (std::vector<Formula> open{f}; !open.empty();) {
    const Formula g = open.back();
    open.pop_back();
    if (formulas.kind(g) == FormulaPool::Kind::Literal) proof.insert(formulas.literal(g));
    std::vector<Formula> parts = formulas.parts(g);
    if (formulas.kind(g) == FormulaPool::Kind::Disjunction) {
      parts = {*std::find_if(parts.begin(), parts.end(), is_true)};
    }
    std::copy_if(parts.begin(), parts.end(), std::back_inserter(open),
                 [&](Formula h) { return used.insert(h).second; });
  }
  return true;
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

ClosedNodes::ClosedNodes(const Problem& problem, Deadline& deadline) : problem_(problem), deadline_(deadline) {
  const FormulaPool& formulas = problem.formulas;
  std::vector<std::vector<int>> groups;
  for (Formula constraint : problem.initial.constraints) {
    for (Formula part : formulas.conjuncts(constraint)) groups.push_back(formulas.facts_of(part));
  }
  for (const std::vector<Literal>& oneof : problem.initial.oneofs) {
    std::vector<int>& group = groups.emplace_back();
    for (Literal l : oneof) group.push_back(l.fact());
  }
  for (const Action& action : problem.actions) {
    for (const auto& [fact, add, del] : action.writes) {
      for (Formula condition : {add, del}) {
        groups.push_back(formulas.facts_of(condition));
        groups.back().push_back(fact);
      }
    }
  }
  component_ = components(problem.facts(), groups);
}

void ClosedNodes::add(int parent, LiteralSet known) { nodes_.push_back({parent, std::move(known), std::nullopt}); }

void ClosedNodes::successor_closed(const PlanGraph& graph, int node) {
  for (int n = node; n >= 0; n = nodes_[n].parent) {
    deadline_.check();
    const Action& action = problem_.actions[graph.nodes[n].action];
    const auto after = [&](bool value) { return of_successor(nodes_[n], action, value, graph.nodes[n].next[value]); };
    nodes_[n].closed = action.observed ? after_sensing(nodes_[n], action, after(false), after(true))
                                       : after_action(nodes_[n], action, after(false));
    if (!nodes_[n].closed) return;
    closed_.push_back(n);
  }
}

bool ClosedNodes::require(Formula f, const LiteralSet& known, LiteralSet& needed) const {
  const std::optional<std::vector<Literal>> literals = problem_.formulas.as_literals(f);
  if (!literals) return prove(problem_.formulas, f, known, needed);
  for (Literal l : *literals) needed.insert(l);
  return true;
}

/// CPOR eq. 6 if the goal is reached. F of the goal is what F(n) and the action tell.
std::optional<ClosedNodes::Requirements> ClosedNodes::of_successor(const Node& node, const Action& action, bool value,
                                                                   int successor) const {
  if (successor == PlanGraph::kOpen) return std::nullopt;
  if (successor != PlanGraph::kGoal) return nodes_[successor].closed;
  LiteralSet known = progress(problem_.formulas, action, node.known);
  if (action.observed) known.insert({*action.observed, value});
  Requirements goal{LiteralSet(problem_.facts()), {}, std::make_shared<Proofs>()};
  if (!require(problem_.goal, known, goal.known)) return std::nullopt;
  return goal;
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
  const auto known = [&](Formula f) { return prove(problem_.formulas, f, node.known, result.known); };
  for (const auto& [fact, add, del] : action.writes) {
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
        const bool either_way =
            by_other != other.end() && std::count(by_other->second.begin(), by_other->second.end(), set);
        if (relevant(literal) && !either_way) {
          set.insert(std::upper_bound(set.begin(), set.end(), observed), observed);
        }
        add_minimal(proofs[literal], std::move(set));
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
  if (!require(action.precondition, node.known, result.known)) return std::nullopt;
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
