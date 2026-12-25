// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "logic/literal.hpp"
#include "util/deadline.hpp"

namespace cpor {

/// Clauses, and searches for a model of them. A Literal is a variable or its negation here.
///
/// The clauses are over the variables 0 .. variables - 1 and over auxiliary ones numbered from there. Only the former
/// get their values by search, and they are a model as soon as all of them have one and unit propagation finds no
/// contradiction. The clauses must be such that the auxiliary variables have fitting values then.
///
/// A search that the deadline stops throws Interrupted and gives no verdict; the clauses stay as they were.
class SatSolver {
 public:
  SatSolver(int variables, int auxiliary, Deadline& deadline);
  SatSolver(SatSolver&&) noexcept;
  ~SatSolver();  // where Engine is complete

  /// Adds the disjunction of the literals; without literals it is false.
  void add_clause(const std::vector<Literal>& literals);

  /// The value of a variable if unit propagation determines it; after a search, also other values that are certain.
  std::optional<bool> fixed(int variable) const;

  /// Whether the clauses have a model.
  bool solve();

  /// Whether the clauses have a model. The one found satisfies the first preference if any model does, then the second
  /// if any of the remaining ones does, and so on; then the other variables are false where possible, lowest first.
  bool solve_preferring(const std::vector<Literal>& preferences);

  /// The value of a variable that is not auxiliary in the model that the last search found.
  bool value(int variable) const;

 private:
  class Engine;

  bool search();

  std::unique_ptr<Engine> engine_;
  int variables_;
  Deadline& deadline_;
};

}  // namespace cpor
