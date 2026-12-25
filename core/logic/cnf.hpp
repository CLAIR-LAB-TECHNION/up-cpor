// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "logic/formula.hpp"

namespace cpor {

/// Clauses over the facts 0 .. facts - 1 and over auxiliary variables numbered from there.
///
/// The clauses of a requirement are linear in its size. A state satisfies the requirements if and only if some values
/// of the auxiliary variables satisfy the clauses, and if it does not, unit propagation from its facts finds a
/// contradiction.
struct Cnf {
  int variables;  // the first free number
  std::vector<std::vector<Literal>> clauses;

  void require(const FormulaPool& formulas, Formula f);
  void require_exactly_one(const std::vector<Literal>& literals);
};

}  // namespace cpor
