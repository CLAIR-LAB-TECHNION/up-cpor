// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/sampler.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <set>

#include "oracles/explicit_belief.hpp"
#include "util/run.hpp"

using namespace cpor;

namespace {

/// Facts 0..n-1 are hidden, the last one is known.
std::shared_ptr<Problem> hidden_facts(int n) {
  auto problem = std::make_shared<Problem>(std::vector<std::string>(n + 1, "p"));
  problem->initial.known.insert({n, true});
  return problem;
}

std::set<State> initial_states(const std::vector<World>& worlds) {
  std::set<State> states;
  for (const World& world : worlds) states.insert(world.initial);
  return states;
}

}  // namespace

TEST_CASE_TEMPLATE("a sample has different worlds, as many as asked for or as there are", AnySampler, RandomSampler,
                   DiverseSampler) {
  const auto problem = hidden_facts(2);
  const ExplicitBelief belief(problem, 10, std::make_shared<Run>());
  Rng rng(0);
  CHECK(initial_states(AnySampler(*problem).sample(belief, 3, rng)).size() == 3);
  CHECK(AnySampler(*problem).sample(belief, 9, rng).size() == 4);
}

TEST_CASE_TEMPLATE("the seed decides the sample", AnySampler, RandomSampler, DiverseSampler) {
  const auto problem = hidden_facts(6);
  const ExplicitBelief belief(problem, 100, std::make_shared<Run>());
  std::set<std::set<State>> samples;
  for (std::uint64_t seed = 0; seed < 10; ++seed) {
    Rng rng(seed), same(seed);
    const std::set<State> states = initial_states(AnySampler(*problem).sample(belief, 2, rng));
    CHECK(states == initial_states(AnySampler(*problem).sample(belief, 2, same)));
    samples.insert(states);
  }
  CHECK(samples.size() > 5);
}

TEST_CASE("a diverse sample differs from its first world wherever it can") {
  const auto problem = hidden_facts(6);
  const ExplicitBelief belief(problem, 100, std::make_shared<Run>());
  Rng rng(0);
  const std::vector<World> sample = DiverseSampler(*problem).sample(belief, 2, rng);
  for (int fact = 0; fact < 6; ++fact) CHECK(sample[0].initial[fact] != sample[1].initial[fact]);
}
