// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "belief/belief.hpp"
#include "belief/initial_belief.hpp"
#include "logic/formula.hpp"
#include "model/problem.hpp"
#include "util/run.hpp"

namespace cpor {

/// Answers questions about the current state by regressing them to the initial state (CPOR §5.2, SDR §5.3).
///
/// Deviation: the papers keep the history and regress every query through all of it. Here a belief keeps the regression
/// of every fact through its history instead. An action extends it by one step, because regress(c, h·a) =
/// regress(regress(c, a), h), and a query is a substitution. The answers are the same, but a query takes no time for
/// the steps that do not matter to it. So the literals that a query or an observation shows to have held at earlier
/// steps, which the papers record to shorten later regressions, are not needed.
///
/// A fact whose value is known is replaced by the value, so formulas remain only for what depends on hidden facts. They
/// share their parts, also between beliefs: an action adds to them in proportion to its effects, a query adds nothing.
/// Formulas that only destroyed beliefs used are dropped when they may have come to outnumber the others.
class RegressionBelief : public Belief {
 public:
  RegressionBelief(const std::shared_ptr<const Problem>& problem, const std::shared_ptr<Run>& run);

  bool consistent() const override;
  bool entails(Formula f, const std::vector<Literal>& assuming = {}) const override;
  LiteralSet known() const override { return known_; }
  Ptr apply(int action) const override;
  Ptr observe(Literal literal) const override;
  std::optional<World> world(const std::vector<Literal>& preferences,
                             const std::vector<State>& excluding = {}) const override;
  std::optional<World> witness(Formula f) const override;

 private:
  /// By fact: a formula that holds in a possible initial state if and only if the fact holds now. Only facts that are
  /// not known have a meaningful one.
  using Regressed = std::vector<Formula>;
  struct Shared;
  class Operation;

  /// The regression of `f` through the history. `memo` may be reused.
  Formula through_history(Formula f, FormulaPool::Memo& memo) const;

  /// The same for a query, simplified by what is known about the initial state.
  Formula at_start(Formula f) const;

  /// Remembers a formula that holds in every possible state.
  void learn(Formula f) const;

  /// Reports a query: its formula, its assumptions or preferences, and whether the answer was yes or a world.
  void trace(const std::string& query, Formula f, const std::vector<Literal>& literals, bool answer) const;

  /// The world that starts in a possible initial state.
  World world_from(State initial) const;

  std::shared_ptr<Shared> shared_;
  InitialBelief::Ptr initial_;
  mutable LiteralSet known_;
  std::shared_ptr<const Regressed> regressed_;
};

}  // namespace cpor
