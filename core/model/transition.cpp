// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/transition.hpp"

#include <algorithm>
#include <optional>

namespace cpor {

namespace {

const Write* find_write(const Action& action, int fact) {
  const auto it = std::lower_bound(action.writes.begin(), action.writes.end(), fact,
                                   [](const Write& write, int f) { return write.fact < f; });
  return it != action.writes.end() && it->fact == fact ? &*it : nullptr;
}

}  // namespace

bool holds(const FormulaPool& formulas, Formula f, const State& state) {
  return *formulas.evaluate(f, [&](int fact) { return std::optional<bool>(state[fact]); });
}

State progress(const FormulaPool& formulas, const Action& action, const State& state) {
  State next = state;
  for (const Write& write : action.writes) {
    const bool value = holds(formulas, write.add, state) || (state[write.fact] && !holds(formulas, write.del, state));
    next.assign({write.fact, value});
  }
  return next;
}

LiteralSet progress(const FormulaPool& formulas, const Action& action, const LiteralSet& known) {
  const auto value_of = [&](int fact) { return known.value(fact); };
  LiteralSet next = known;
  for (const Write& write : action.writes) {
    const std::optional<bool> before = value_of(write.fact);
    const std::optional<bool> add = formulas.evaluate(write.add, value_of);
    const std::optional<bool> del = formulas.evaluate(write.del, value_of);
    const bool true_after = add == true || (before == true && del == false);
    const bool false_after = add == false && (before == false || del == true);
    const Literal positive(write.fact, true);
    next.erase(positive);
    next.erase(~positive);
    if (true_after) next.insert(positive);
    if (false_after) next.insert(~positive);
  }
  return next;
}

Formula regress(FormulaPool& formulas, const Action& action, Formula f, FormulaPool::Memo& memo) {
  return formulas.substitute(
      f,
      [&](int fact) -> Formula {
        const Formula positive = Literal(fact, true);
        const Write* write = find_write(action, fact);
        if (!write) return positive;
        // Where the fact is false there is nothing to delete, so `del` is only read where it is true.
        FormulaPool::Memo of_del;
        const Formula del = formulas.substitute(
            write->del, [&](int f) { return f == fact ? Formula(true) : Formula(Literal(f, true)); }, of_del);
        return formulas.disjunction({write->add, formulas.conjunction({positive, ~del})});
      },
      memo);
}

}  // namespace cpor
