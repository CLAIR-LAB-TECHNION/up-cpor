// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/belief_space.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "model/transition.hpp"
#include "oracles/explicit_belief.hpp"
#include "util/run.hpp"

namespace cpor {

BeliefSpace explore_beliefs(const Problem& problem) {
  using States = std::set<State>;
  std::vector<States> beliefs;
  std::map<States, int> number;
  const auto add = [&](const States& states) {
    const auto [it, is_new] = number.emplace(states, static_cast<int>(beliefs.size()));
    if (is_new) beliefs.push_back(states);
    return it->second;
  };
  const auto all_satisfy = [&](const States& states, Formula f) {
    return std::all_of(states.begin(), states.end(), [&](const State& s) { return holds(problem.formulas, f, s); });
  };

  States initial;
  const ExplicitBelief worlds(std::make_shared<Problem>(problem), 1000, std::make_shared<Run>());
  for (const World& world : worlds.worlds()) initial.insert(world.initial);
  add(initial);

  std::vector<std::vector<std::vector<int>>> choices;  // belief -> applicable action -> the beliefs it can lead to
  for (std::size_t b = 0; b < beliefs.size(); ++b) {
    choices.emplace_back();
    for (const Action& action : problem.actions) {
      const States& states = beliefs[b];
      if (!all_satisfy(states, action.precondition)) continue;
      States by_value[2];
      for (const State& s : states) {
        by_value[action.observed && s[*action.observed]].insert(progress(problem.formulas, action, s));
      }
      std::vector<int> outcomes;
      for (const States& outcome : by_value) {
        if (!outcome.empty()) outcomes.push_back(add(outcome));
      }
      choices[b].push_back(outcomes);
    }
  }

  std::vector<bool> solved;
  for (const States& states : beliefs) solved.push_back(all_satisfy(states, problem.goal));
  for (bool changed = true; changed;) {
    changed = false;
    for (std::size_t b = 0; b < beliefs.size(); ++b) {
      const auto leads_to_solved = [&](const std::vector<int>& outcomes) {
        return std::all_of(outcomes.begin(), outcomes.end(), [&](int next) { return solved[next]; });
      };
      if (!solved[b] && std::any_of(choices[b].begin(), choices[b].end(), leads_to_solved)) {
        solved[b] = changed = true;
      }
    }
  }
  return {solved[0], std::all_of(solved.begin(), solved.end(), [](bool s) { return s; })};
}

}  // namespace cpor
