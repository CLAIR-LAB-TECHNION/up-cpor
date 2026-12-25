// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/problem.hpp"

#include <map>
#include <utility>

namespace cpor {

void Problem::add_action(std::string name, Formula precondition, const std::vector<Effect>& effects) {
  std::map<int, std::pair<std::vector<Formula>, std::vector<Formula>>> conditions;  // fact -> (adding, deleting)
  for (const Effect& effect : effects) {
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

}  // namespace cpor
