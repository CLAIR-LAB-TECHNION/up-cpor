// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/sampler.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <vector>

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

/// Records what is preferred. In the present state of its worlds all facts are false, whatever they were initially.
struct RecordingBelief : ExplicitBelief {
  explicit RecordingBelief(const std::shared_ptr<Problem>& problem)
      : ExplicitBelief(problem, 100, std::make_shared<Run>()) {}
  std::optional<World> world(const std::vector<Literal>& preferred,
                             const std::vector<State>& excluding) const override {
    preferences.push_back(preferred);
    std::optional<World> world = ExplicitBelief::world(preferred, excluding);
    if (world) world->current = State(world->initial.facts());
    return world;
  }
  mutable std::vector<std::vector<Literal>> preferences;
};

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

TEST_CASE("a sample late in an execution knows the initial and the present state of its worlds") {
  const Literal p(0, true), q(1, true), done(2, true);
  const auto problem = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "done"});
  problem->initial.known.insert(~q);
  problem->initial.known.insert(~done);
  problem->add_action("start", p, {{Formula(true), q}});
  problem->add_action("finish", q, {{Formula(true), done}});
  const ExplicitBelief belief(problem, 10, std::make_shared<Run>());
  Rng rng(0);
  const std::vector<World> sample = RandomSampler(*problem).sample(*belief.observe(p)->apply(0)->apply(1), 5, rng);
  REQUIRE(sample.size() == 1);
  State initial(3), current(3);
  initial.assign(p);
  for (Literal l : {p, q, done}) current.assign(l);
  CHECK(sample.front() == World{initial, current});
}

TEST_CASE_TEMPLATE("every hidden fact has a random preference, in a random order", AnySampler, RandomSampler,
                   DiverseSampler) {
  const auto problem = hidden_facts(6);
  std::set<int> first;
  std::set<bool> values;
  for (std::uint64_t seed = 0; seed < 10; ++seed) {
    const RecordingBelief belief(problem);
    Rng rng(seed);
    AnySampler(*problem).sample(belief, 1, rng);
    std::vector<Literal> preferences = belief.preferences.front();
    first.insert(preferences.front().fact());
    values.insert(preferences.front().value());
    std::sort(preferences.begin(), preferences.end());
    REQUIRE(preferences.size() == 6);
    for (int fact = 0; fact < 6; ++fact) CHECK(preferences[fact].fact() == fact);
  }
  CHECK(first.size() > 1);
  CHECK(values.size() == 2);
}

TEST_CASE("a diverse sample prefers the opposite of what its worlds agree on, and then random values") {
  // Of the facts 0 to 3 one is true, and of the facts 4 to 7 one is false, so several worlds can agree on any value.
  const auto problem = hidden_facts(8);
  for (bool value : {true, false}) {
    std::vector<Literal>& literals = problem->initial.oneofs.emplace_back();
    for (int i = 0; i < 4; ++i) literals.emplace_back(value ? i : 4 + i, value);
  }
  std::set<int> first;
  std::set<bool> random_values;
  for (std::uint64_t seed = 0; seed < 10; ++seed) {
    const RecordingBelief belief(problem);
    Rng rng(seed);
    const std::vector<World> sample = DiverseSampler(*problem).sample(belief, 4, rng);
    for (std::size_t chosen = 1; chosen < 4; ++chosen) {
      const auto differ_on = [&](int fact) {
        const auto differs = [&](const World& world) { return world.initial[fact] != sample[0].initial[fact]; };
        return std::any_of(sample.begin(), sample.begin() + chosen, differs);
      };
      const std::vector<Literal>& preferences = belief.preferences.at(chosen);
      CHECK(
          std::is_partitioned(preferences.begin(), preferences.end(), [&](Literal l) { return !differ_on(l.fact()); }));
      for (Literal l : preferences) {
        if (differ_on(l.fact())) {
          random_values.insert(l.value());
        } else {
          CHECK(l.value() != sample[0].initial[l.fact()]);
        }
      }
      CHECK(preferences.size() == 8);
      first.insert(preferences.front().fact());
    }
  }
  CHECK(first.size() > 4);
  CHECK(random_values.size() == 2);
}
