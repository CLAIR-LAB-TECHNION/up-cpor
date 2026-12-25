// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "belief/belief.hpp"
#include "util/run.hpp"

namespace cpor {

/// The belief as the list of all possible worlds.
class ExplicitBelief : public Belief {
 public:
  /// The belief before any action. Throws UnsupportedProblem if there are more than `max_worlds` initial states.
  ExplicitBelief(std::shared_ptr<const Problem> problem, std::size_t max_worlds, std::shared_ptr<Run> run);

  /// The possible worlds. Of two worlds, the one comes first whose initial state has the value false for the first
  /// fact on which the initial states differ.
  const std::vector<World>& worlds() const { return worlds_; }

  bool consistent() const override { return !worlds_.empty(); }
  bool entails(Formula f, const std::vector<Literal>& assuming = {}) const override;
  /// All literals that hold in every possible state.
  LiteralSet known() const override;
  /// Throws std::logic_error if the precondition is not entailed.
  Ptr apply(int action) const override;
  Ptr observe(Literal literal) const override;
  std::optional<World> world(const std::vector<Literal>& preferences,
                             const std::vector<State>& excluding = {}) const override;
  std::optional<World> witness(Formula f) const override;

 private:
  std::shared_ptr<const Problem> problem_;
  std::shared_ptr<Run> run_;
  std::vector<World> worlds_;
};

}  // namespace cpor
