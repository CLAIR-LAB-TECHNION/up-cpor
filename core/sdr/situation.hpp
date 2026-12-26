// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <vector>

#include "belief/belief.hpp"
#include "model/problem.hpp"

namespace cpor {

/// What the agent knows at one point of an execution, and the possible worlds it plans for there.
///
/// Deviation: SDR Alg. 2 draws a new sample for every plan. Here the sample stays until an observation contradicts s',
/// and a plan that fails only adds a witness (SDR §5.1), on top of the size of the sample. A plan that ends without the
/// goal adds one as well, and witnesses stay as long as they are possible, also after observations. So no plan fails in
/// a world in which an earlier one did, which SDR §5.2 asks for to ensure progress.
struct Situation {
  Belief::Ptr belief;
  std::vector<World> sample;     // s' first; empty when a fresh sample is needed
  std::vector<World> witnesses;  // worlds in which an earlier plan failed; they stay while they are possible

  /// The sample and the witnesses, each world once, s' first.
  std::vector<World> worlds() const;

  /// Whether `f` holds in every possible state in which the literals `assuming` hold.
  bool knows(const Problem& problem, Formula f, const std::vector<Literal>& assuming = {}) const;
  /// Whether observing `fact` could tell nothing new.
  bool knows_value(const Problem& problem, int fact) const;

  /// Looks for a possible world in which `f` does not hold and adds it to the witnesses. False if `f` is known.
  bool add_witness(Formula f);

  /// The situation after an action that changes facts.
  Situation after(const Problem& problem, int action) const;
  /// The situation after observing `literal`. The sample is kept only if s' agrees with the observation.
  Situation after(Literal literal) const;
};

}  // namespace cpor
