// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "logic/formula.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"

namespace cpor {

/// The states the agent considers possible after a history of actions and observations.
///
/// A belief is never changed: applying an action or observing a literal gives a new belief, so the branches of a
/// plan share what they have in common and cannot disturb each other. Formulas are those of the problem and speak
/// about the current state. A query that cannot be answered throws (Interrupted, std::bad_alloc); no exception
/// means yes or no.
class Belief {
 public:
  using Ptr = std::shared_ptr<Belief>;

  virtual ~Belief() = default;

  /// False if no state is possible, which only contradictory constraints or observations cause.
  virtual bool consistent() const = 0;

  /// Whether `f` holds in every possible state in which the literals `assuming` hold. True if there is none.
  virtual bool entails(Formula f, const std::vector<Literal>& assuming = {}) const = 0;

  /// Literals that hold in every possible state: F(n) of CPOR §5.2. Some that hold may be missing; an observed literal
  /// and those of a conjunction that entails(), without assumptions, or witness() proved are included from then on.
  virtual LiteralSet known() const = 0;

  /// The belief after an action of the problem, whose precondition must be entailed.
  virtual Ptr apply(int action) const = 0;

  /// The belief after `literal` was observed to hold now.
  virtual Ptr observe(Literal literal) const = 0;

  /// A possible world whose initial state is not in `excluding`, or nothing if there is none.
  ///
  /// `preferences` are literals about the initial state. The world satisfies the first of them if any allowed world
  /// does, then the second if any of the remaining ones does, and so on; facts that are not decided this way are
  /// false where possible, lower facts first. So the answer depends only on the belief and the arguments.
  virtual std::optional<World> world(const std::vector<Literal>& preferences,
                                     const std::vector<State>& excluding = {}) const = 0;

  /// A possible world in which `f` does not hold now, or nothing if `f` is entailed. Undecided facts are chosen as
  /// in world() without preferences.
  virtual std::optional<World> witness(Formula f) const = 0;
};

}  // namespace cpor
