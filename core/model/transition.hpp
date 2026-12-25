// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "logic/formula.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"

namespace cpor {

// The effect of an action on a fact p, in terms of the state before the action, is
//
//     p' = add(p) or (p and not del(p)).
//
// Every function below is this equation.
//
// Deviation: CPOR §5.2 and SDR §5.3.1 assume that the effects of an action never contradict each other. Here
// an action may add and delete a fact at once, and adding wins, as in PDDL. Without such actions the equation
// is the papers' c(a,p) or (p and not c(a,not p)).

/// The state that `action` leads to.
State progress(const FormulaPool& formulas, const Action& action, const State& state);

/// The literals that hold after `action` as far as this follows from the literals in `known` one fact at a time.
/// Sound, but not complete.
LiteralSet progress(const FormulaPool& formulas, const Action& action, const LiteralSet& known);

/// A formula that holds before `action` if and only if `f` holds after it (CPOR eq. 2). The precondition of the
/// action is not part of it. `memo` may be reused for the same action.
Formula regress(FormulaPool& formulas, const Action& action, Formula f, FormulaPool::Memo& memo);

/// Whether `f` holds in `state`.
bool holds(const FormulaPool& formulas, Formula f, const State& state);

}  // namespace cpor
