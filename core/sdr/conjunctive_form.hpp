// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "logic/literal.hpp"
#include "model/problem.hpp"
#include "model/state.hpp"
#include "util/deadline.hpp"

namespace cpor {

/// A problem rewritten so that every condition is a conjunction of literals, as in a classical task. Its variables are
/// the facts of the problem, under the same numbers, and some more.
///
/// Deviation: SDR §2 has only such conditions. CPOR §2.1 allows any formula, but does not say how to translate it.
///
/// * A disjunction in a precondition or in the goal becomes a variable that the actions keep up to date.
/// * The condition of an effect is distributed: the action gets an effect for each term of its disjunctive normal form.
/// * Where one of these takes too much, helper operators evaluate the disjunctions instead, one operator for each level
///   of nesting. They can only run directly before the action or, for the goal, at the end of the plan.
///
/// Too much is more than `growth` times the size of the problem for the updates of all variables together, and more
/// than `growth` times the size of the condition for its terms. So the result is linear in the size of the problem.
/// Helper operators are the last resort because a classical planner counts them as steps of its plan.
///
/// The form does not depend on a state, so one serves all translations of a problem.
class ConjunctiveForm {
 public:
  /// Makes the literals of `set` true if those of `condition` hold before the operator.
  struct Effect {
    std::vector<Literal> condition;
    std::vector<Literal> set;
  };
  /// Effects that contradict each other never happen together.
  struct Operator {
    std::optional<int> action;          // of the problem; nothing for a helper operator
    std::vector<Literal> precondition;  // never empty
    std::vector<Effect> effects;
    std::optional<int> observed;
  };

  static constexpr std::size_t kGrowth = 8;

  ConjunctiveForm(const Problem& problem, Deadline& deadline, std::size_t growth = kGrowth);

  int variables() const { return variables_; }
  const std::vector<Operator>& operators() const { return operators_; }
  const std::vector<Literal>& goal() const { return goal_; }

  /// The values of all variables in a state of the problem.
  State extend(const State& state) const;

 private:
  int facts_;
  /// Variable facts_ + i says that all of definitions_[i] hold. The variables after these are false except between a
  /// helper operator and its action.
  std::vector<std::vector<Literal>> definitions_;
  int variables_;
  std::vector<Operator> operators_;
  std::vector<Literal> goal_;
};

}  // namespace cpor
