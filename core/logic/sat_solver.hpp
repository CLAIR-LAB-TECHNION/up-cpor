// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "logic/literal.hpp"
#include "util/deadline.hpp"

namespace cpor {

/// Clauses, and searches for a model of them. A Literal is a variable or its negation here.
///
/// The clauses are over the variables 0 .. variables - 1 and over auxiliary ones that are added. Only the former
/// get their values by search, and they are a model as soon as all of them have one and unit propagation finds no
/// contradiction. The clauses must be such that the auxiliary variables have fitting values then, also together with
/// the assumption of a search.
///
/// A search that the deadline stops throws Interrupted and gives no verdict; the clauses stay as they were.
class SatSolver {
 public:
  SatSolver(int variables, Deadline& deadline);
  ~SatSolver();  // where Engine is complete

  /// Adds auxiliary variables, numbered after those that there are.
  void add_auxiliary(int count);

  /// Adds the disjunction of the literals; without literals it is false.
  void add_clause(const std::vector<Literal>& literals);

  /// The value of a variable if unit propagation determines it; after a search, also other values that are certain.
  std::optional<bool> fixed(int variable) const;

  /// Lets the next search try the literal before its negation. This is only a start: a search can change it, and
  /// after solve_preferring() it has no effect.
  void try_first(Literal l);

  /// Whether the clauses have a model.
  bool solve();

  /// Whether the clauses have a model in which the assumption holds, which can be about an auxiliary variable. No
  /// answer if there were that many conflicts when the solver makes its next decision; so there can be more.
  std::optional<bool> solve(Literal assumption, std::int64_t max_conflicts);

  /// Whether the clauses have a model. The one found satisfies the first preference if any model does, then the second
  /// if any of the remaining ones does, and so on; then the other variables are false where possible, lowest first.
  bool solve_preferring(const std::vector<Literal>& preferences);

  /// The value of a variable that is not auxiliary in the model that the last search found.
  bool value(int variable) const;

 private:
  class Engine;

  void add_variables(int count, bool auxiliary);

  std::unique_ptr<Engine> engine_;
  int variables_;
};

}  // namespace cpor
