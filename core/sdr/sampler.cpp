// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/sampler.hpp"

#include <algorithm>
#include <optional>

namespace cpor {

Sampler::Sampler(const Problem& problem) {
  for (int fact = 0; fact < problem.facts(); ++fact) {
    if (problem.is_hidden(fact)) hidden_.push_back(fact);
  }
}

std::vector<int> Sampler::shuffled_facts(Rng& rng) const {
  std::vector<int> facts = hidden_;
  rng.shuffle(facts);
  return facts;
}

std::vector<World> Sampler::sample(const Belief& belief, int size, Rng& rng) const {
  std::vector<World> chosen;
  std::vector<State> excluding;
  while (static_cast<int>(chosen.size()) < size) {
    const std::optional<World> world = belief.world(preferences(chosen, rng), excluding);
    if (!world) break;
    chosen.push_back(*world);
    excluding.push_back(world->initial);
  }
  return chosen;
}

std::vector<Literal> RandomSampler::preferences(const std::vector<World>&, Rng& rng) const {
  std::vector<Literal> result;
  for (int fact : shuffled_facts(rng)) result.emplace_back(fact, rng.coin());
  return result;
}

std::vector<Literal> DiverseSampler::preferences(const std::vector<World>& chosen, Rng& rng) const {
  std::vector<Literal> opposite, any;
  for (int fact : shuffled_facts(rng)) {
    const auto is_true = [&](const World& world) { return world.initial[fact]; };
    const auto count = std::count_if(chosen.begin(), chosen.end(), is_true);
    if (!chosen.empty() && (count == 0 || count == static_cast<std::ptrdiff_t>(chosen.size()))) {
      opposite.emplace_back(fact, count == 0);
    } else {
      any.emplace_back(fact, rng.coin());
    }
  }
  opposite.insert(opposite.end(), any.begin(), any.end());
  return opposite;
}

}  // namespace cpor
