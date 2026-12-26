// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/problem.hpp"

#include <cstddef>
#include <map>
#include <set>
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
  const std::vector<int> tokens = formulas.to_postfix(f);
  std::set<int> used;  // the facts and, numbered after them, the tokens whose formulas occur again
  for (int token : tokens) used.insert(token / 2);
  std::vector<std::string> operands;
  for (std::size_t i = 0; i < tokens.size(); ++i) {
    if (tokens[i] >= 0) {
      const Literal l = Literal::from_code(tokens[i]);
      const int part = l.fact() - problem.facts();
      const std::string name = part < 0 ? problem.fact_names[l.fact()] : "#" + std::to_string(part);
      operands.push_back((l.value() ? "" : "not ") + name);
      continue;
    }
    const bool conjunction = tokens[i] % 2 == 0;
    const auto count = static_cast<std::ptrdiff_t>(-2 - tokens[i]) / 2;
    const auto first = operands.end() - count;
    std::string joined = used.count(problem.facts() + static_cast<int>(i)) > 0 ? "#" + std::to_string(i) + "=(" : "(";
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
