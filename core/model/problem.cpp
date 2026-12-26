// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/problem.hpp"

#include <map>
#include <utility>

namespace cpor {

void Problem::add_action(std::string name, Formula precondition, const std::vector<Effect>& effects) {
  std::map<int, std::pair<std::vector<Formula>, std::vector<Formula>>> conditions;  // fact -> (adding, deleting)
  for (const Effect& effect : effects) {
    if (effect.condition == Formula(false)) continue;
    auto& [adding, deleting] = conditions[effect.literal.fact()];
    (effect.literal.value() ? adding : deleting).push_back(effect.condition);
  }
  Action action{std::move(name), precondition, {}, std::nullopt};
  for (auto& [fact, of_fact] : conditions) {
    action.writes.push_back(
        {fact, formulas.disjunction(std::move(of_fact.first)), formulas.disjunction(std::move(of_fact.second))});
  }
  actions.push_back(std::move(action));
}

void Problem::add_sensing_action(std::string name, Formula precondition, int observed) {
  actions.push_back({std::move(name), precondition, {}, observed});
}

std::string text(const Problem& problem, const FormulaPool& formulas, Formula f) {
  std::vector<std::string> operands;
  for (int token : formulas.to_postfix(f)) {
    if (token >= 0) {
      const Literal l = Literal::from_code(token);
      operands.push_back((l.value() ? "" : "not ") + problem.fact_names[l.fact()]);
      continue;
    }
    const bool conjunction = token % 2 == 0;
    const auto count = static_cast<std::ptrdiff_t>(-2 - token) / 2;
    const auto first = operands.end() - count;
    std::string joined = "(";
    for (auto operand = first; operand != operands.end(); ++operand) {
      if (operand != first) joined += conjunction ? " and " : " or ";
      joined += *operand;
    }
    joined += ")";
    operands.erase(first, operands.end());
    operands.push_back(count > 0 ? joined : conjunction ? "true" : "false");
  }
  return operands.front();
}

}  // namespace cpor
