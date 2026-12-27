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
/// The SAT solver of possible() is kept with its clauses for the next question, until another object is made from this
/// one: the next questions are about that then, and a long chain of objects would keep a solver for each.
///
/// Before the solver is asked, up to three states are tried that it has found. They are replaced in turn, and the
/// search for each tries other values first, so that together they answer many different questions: false for the first
/// one, the opposite of the last one in the list for the second, and the values of the last one for the third, which so
/// collects what the questions have in common.
///
/// The metric "sat" counts the questions that the solver was asked, and its time includes that for loading the clauses;
/// "sat_load" counts how often that was done.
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
  static constexpr std::size_t kExamples = 3;

  /// A SAT solver with the clauses of this belief.
  class Search;

  /// Adds the literals that follow by unit propagation to the known ones.
  void propagate();

  /// A state that satisfies `f`, if there is one.
  std::optional<State> find(const FormulaPool& formulas, Formula f) const;

  std::shared_ptr<Run> run_;
  Ptr base_;
  Cnf added_;                               // its auxiliary variables are numbered after those of the bases
  LiteralSet known_;                        // includes what is known in the bases
  bool is_newest_ = true;                   // nothing was made from it
  mutable std::unique_ptr<Search> search_;  // that of the last call of possible(), if it is worth keeping
  mutable std::vector<State> examples_;     // at most kExamples
  mutable std::size_t next_example_ = 0;    // the one that the next search replaces or adds
};

}  // namespace cpor
