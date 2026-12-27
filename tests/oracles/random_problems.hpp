// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

#include "logic/formula.hpp"
#include "model/problem.hpp"
#include "util/rng.hpp"

namespace cpor {

struct RandomProblemOptions {
  int facts = 5;            // at least one
  int hidden = 3;           // facts without a known initial value
  int oneofs = 1;           // over up to four hidden facts each; some have one of them twice
  bool long_oneof = false;  // the first of them is over all hidden facts
  int disjunctions = 1;     // constraints, over up to three hidden facts each, or any formulas over these
  int actions = 3;          // that change facts
  int sensing_actions = 2;  // that observe one
  int effects = 4;          // at most so many for each action
  bool conditional_effects = true;
  bool conflicting_effects = true;  // an action may add and delete the same fact
  int formula_depth = 1;            // of the preconditions, the conditions of effects, the goal and some constraints
};

/// A random problem with at least one initial state. About half of its actions have no precondition.
std::shared_ptr<Problem> random_problem(const RandomProblemOptions& options, Rng& rng);

/// A random problem whose plans branch: a corridor of `stages` steps, each of which can be taken in two to five ways
/// that need one or two hidden literals, the first two of them opposite ones. The hidden facts are linked by random
/// constraints. Most of them can be sensed, at some stage or at any; the others only follow from what is sensed. Some
/// can be set. Preconditions are conjunctions of literals. Effects are unconditional, except some on hidden facts whose
/// condition never holds.
///
/// With `any_conditions`, there are also effects with any conditions on the hidden facts and on a flag that some steps
/// need, and some preconditions and goals have disjunctions.
std::shared_ptr<Problem> random_corridor(int stages, int hidden, Rng& rng, bool any_conditions = false);

/// A random formula: a conjunction of one to three parts, each of them a literal or, unless `depth` is 0, the
/// negation of a random formula whose depth is one less. Depth 0 gives the conjunctions of literals.
Formula random_formula(FormulaPool& pool, int depth, Rng& rng);

}  // namespace cpor
