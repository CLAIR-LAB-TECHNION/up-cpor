// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "logic/cnf.hpp"
#include "logic/formula.hpp"
#include "logic/literal.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"
#include "util/run.hpp"

namespace cpor {

/// The initial states that are possible after some observations, as clauses.
///
/// It never changes. An observation gives a new object that holds only the added clauses and points to the one it was
/// made from, so branches share what they have in common.
///
/// The metric "sat" counts the searches of the SAT solver; its time includes that for loading the clauses.
class InitialBelief {
 public:
  using Ptr = std::shared_ptr<InitialBelief>;

  InitialBelief(const Problem& problem, std::shared_ptr<Run> run);

  /// The states of `base` that satisfy `f`.
  InitialBelief(Ptr base, const FormulaPool& formulas, Formula f);

  InitialBelief(const InitialBelief&) = delete;
  InitialBelief& operator=(const InitialBelief&) = delete;
  ~InitialBelief();

  /// The literals that follow by unit propagation.
  const LiteralSet& known() const { return known_; }

  /// Whether one of the states satisfies `f`.
  bool possible(const FormulaPool& formulas, Formula f) const;

  /// The state that Belief::world() defines among those that satisfy `f` and are not in `excluding`.
  std::optional<State> preferred_state(const FormulaPool& formulas, Formula f, const std::vector<Literal>& preferences,
                                       const std::vector<State>& excluding) const;

 private:
  /// A search for the states that satisfy the clauses of this belief and those of `query`.
  class Search;

  /// Adds the literals that follow by unit propagation to the known ones.
  void propagate();

  std::shared_ptr<Run> run_;
  Ptr base_;
  Cnf added_;                             // its auxiliary variables are numbered after those of the bases
  LiteralSet known_;                      // includes what is known in the bases
  mutable std::optional<State> example_;  // the state found last; it answers most questions whether a state is possible
};

}  // namespace cpor
