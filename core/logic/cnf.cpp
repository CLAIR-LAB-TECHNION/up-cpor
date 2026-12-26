// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/cnf.hpp"

#include <map>
#include <optional>
#include <set>
#include <utility>

namespace cpor {

void Cnf::require(const FormulaPool& formulas, Formula f) {
  // Tseitin's encoding. A variable only has to imply the formula it stands for: in all other clauses it occurs
  // positively, so it does no harm to make it true exactly where its formula holds.
  std::vector<std::pair<std::optional<Literal>, Formula>> pending{{std::nullopt, f}};  // (variable, its formula)
  std::map<Formula, Literal> variable_of;
  std::set<Formula> required;  // parts of a conjunction of conjunctions
  const auto literal_of = [&](Formula part) {
    if (formulas.kind(part) == FormulaPool::Kind::Literal) return formulas.literal(part);
    const auto [entry, is_new] = variable_of.try_emplace(part, variables, true);
    if (is_new) {
      ++variables;
      pending.emplace_back(entry->second, part);
    }
    return entry->second;
  };
  while (!pending.empty()) {
    const auto [variable, formula] = pending.back();
    pending.pop_back();
    if (formulas.kind(formula) == FormulaPool::Kind::Conjunction) {
      for (Formula part : formulas.parts(formula)) {
        if (variable) {
          clauses.push_back({~*variable, literal_of(part)});
        } else if (required.insert(part).second) {
          pending.emplace_back(std::nullopt, part);
        }
      }
    } else if (formula != Formula(true)) {
      std::vector<Literal> clause;
      if (variable) clause.push_back(~*variable);
      if (formulas.kind(formula) == FormulaPool::Kind::Literal) clause.push_back(formulas.literal(formula));
      for (Formula part : formulas.parts(formula)) clause.push_back(literal_of(part));
      clauses.push_back(std::move(clause));
    }
  }
}

void Cnf::require_exactly_one(const std::vector<Literal>& literals) {
  constexpr std::size_t kPairwise = 6;  // up to here the pairs are fewer clauses than the encoding below
  clauses.push_back(literals);
  if (literals.size() <= kPairwise) {
    for (std::size_t i = 0; i < literals.size(); ++i) {
      for (std::size_t j = i + 1; j < literals.size(); ++j) clauses.push_back({~literals[i], ~literals[j]});
    }
    return;
  }
  for (std::size_t i = 0; i + 1 < literals.size(); ++i) {
    const Literal one_so_far(variables++, true);  // implied if one of the literals 0 .. i holds
    if (i > 0) clauses.push_back({~Literal(one_so_far.fact() - 1, true), one_so_far});
    clauses.push_back({~literals[i], one_so_far});
    clauses.push_back({~one_so_far, ~literals[i + 1]});
  }
}

}  // namespace cpor
