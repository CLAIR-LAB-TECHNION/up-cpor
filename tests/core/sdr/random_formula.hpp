// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

#include "logic/formula.hpp"
#include "util/rng.hpp"

namespace cpor {

/// A formula in which conjunctions and disjunctions alternate. Conjunctions are longer where there are more facts, so
/// that some have many terms.
inline Formula random_formula(FormulaPool& pool, Rng& rng, std::uint64_t depth, bool conjunction) {
  if (depth == 0 || rng.below(6) == 0) return Literal(static_cast<int>(rng.below(pool.facts())), rng.coin());
  std::vector<Formula> parts;
  for (std::uint64_t i = 0, n = 2 + rng.below(conjunction ? pool.facts() / 2 : 2); i < n; ++i) {
    parts.push_back(random_formula(pool, rng, depth - 1, !conjunction));
  }
  return conjunction ? pool.conjunction(parts) : pool.disjunction(parts);
}

}  // namespace cpor
