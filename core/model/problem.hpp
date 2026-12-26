// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "logic/formula.hpp"
#include "util/narrow.hpp"

namespace cpor {

/// Sets the fact of `literal` to its value if `condition` holds before the action.
struct Effect {
  Formula condition;
  Literal literal;
};

/// Everything an action does to one fact: `add` and `del` are the disjunctions of the conditions under which
/// it sets the fact true and false. They are not both the constant false: that would not write the fact.
struct Write {
  int fact;
  Formula add;
  Formula del;
};

/// A ground action. It either changes facts or observes one.
struct Action {
  std::string name;
  Formula precondition;
  std::vector<Write> writes;  // at most one per fact, in the order of the facts
  std::optional<int> observed;
};

/// What is known about the initial state. A fact without a literal in `known` is hidden.
struct InitialCondition {
  LiteralSet known;
  std::vector<Formula> constraints;          // each holds
  std::vector<std::vector<Literal>> oneofs;  // exactly one literal of each holds, and a repeated one counts every time
};

/// A ground contingent planning problem. Facts and actions are numbered from 0; the formulas belong to `formulas`.
struct Problem {
  explicit Problem(std::vector<std::string> names)
      : fact_names(std::move(names)), formulas(facts()), initial{LiteralSet(facts()), {}, {}} {}

  int facts() const { return narrow<int>(fact_names.size()); }
  bool is_hidden(int fact) const {
    return !initial.known.contains({fact, true}) && !initial.known.contains({fact, false});
  }

  void add_action(std::string name, Formula precondition, const std::vector<Effect>& effects);
  void add_sensing_action(std::string name, Formula precondition, int observed);

  std::vector<std::string> fact_names;
  FormulaPool formulas;
  std::vector<Action> actions;
  InitialCondition initial;
  Formula goal{true};
};

/// `f` with the names of the facts, for people. `formulas` is any pool over the facts of the problem. A conjunction or
/// disjunction that occurs several times is written once and numbered: "((#2=(p and q) or r) and (not #2 or s))".
std::string text(const Problem& problem, const FormulaPool& formulas, Formula f);

}  // namespace cpor
