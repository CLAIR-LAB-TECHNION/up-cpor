// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "belief/belief.hpp"
#include "util/rng.hpp"

namespace cpor {

/// Chooses which possible worlds a plan is made for (SDR §5.1, §5.3.2).
class Sampler {
 public:
  virtual ~Sampler() = default;

  /// Up to `size` different worlds of the belief, fewer if it has fewer. The first one is s', the world that is
  /// assumed to be the real one.
  virtual std::vector<World> sample(const Belief& belief, int size, Rng& rng) const = 0;
};

}  // namespace cpor
