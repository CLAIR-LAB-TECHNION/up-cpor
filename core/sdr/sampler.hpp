// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "belief/belief.hpp"
#include "model/problem.hpp"
#include "util/rng.hpp"

namespace cpor {

/// Chooses the possible worlds that a plan is made for (SDR §5.1, §5.3.2).
class Sampler {
 public:
  explicit Sampler(const Problem& problem);
  virtual ~Sampler() = default;

  /// Up to `size` different worlds of the belief, fewer if it has fewer. The first one is s', the world that is
  /// assumed to be the real one.
  std::vector<World> sample(const Belief& belief, int size, Rng& rng) const;

 protected:
  /// What the next world should look like, as Belief::world() takes it.
  virtual std::vector<Literal> preferences(const std::vector<World>& chosen, Rng& rng) const = 0;

  /// The hidden facts in a random order.
  std::vector<int> shuffled_facts(Rng& rng) const;

 private:
  std::vector<int> hidden_;
};

/// Prefers a random value for every hidden fact.
class RandomSampler : public Sampler {
 public:
  using Sampler::Sampler;

 protected:
  std::vector<Literal> preferences(const std::vector<World>& chosen, Rng& rng) const override;
};

/// Prefers worlds that differ from the chosen ones: first the opposite of every value on which those agree.
///
/// Deviation: SDR §5.3.2 chooses every value at random, as RandomSampler does.
class DiverseSampler : public Sampler {
 public:
  using Sampler::Sampler;

 protected:
  std::vector<Literal> preferences(const std::vector<World>& chosen, Rng& rng) const override;
};

}  // namespace cpor
