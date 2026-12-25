// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/checked_belief.hpp"

#include <stdexcept>
#include <utility>

namespace cpor {

namespace {

std::string describe(const Problem& problem, Literal l) {
  return (l.value() ? "" : "not ") + problem.fact_names[l.fact()];
}

std::string describe(const Problem& problem, const std::vector<Literal>& literals) {
  std::string text = "[";
  for (Literal l : literals) text += (text.size() > 1 ? ", " : "") + describe(problem, l);
  return text + "]";
}

/// Every operator before its operands.
std::string describe(const Problem& problem, Formula f) {
  std::vector<std::string> stack;
  for (int token : problem.formulas.to_postfix(f)) {
    if (token >= 0) {
      stack.push_back(describe(problem, Literal::from_code(token)));
      continue;
    }
    const auto first = stack.end() - (-2 - token) / 2;
    std::string text = token % 2 == 0 ? "and(" : "or(";
    for (auto operand = first; operand != stack.end(); ++operand) text += (operand == first ? "" : ", ") + *operand;
    stack.erase(first, stack.end());
    stack.push_back(text + ")");
  }
  return stack.front();
}

/// The facts that are true.
std::string describe(const Problem& problem, const State& state) {
  std::vector<Literal> literals;
  for (int fact = 0; fact < state.facts(); ++fact) {
    if (state[fact]) literals.emplace_back(fact, true);
  }
  return describe(problem, literals);
}

std::string describe(const Problem&, bool answer) { return answer ? "true" : "false"; }

std::string describe(const Problem& problem, const std::optional<World>& world) {
  if (!world) return "none";
  return describe(problem, world->initial) + ", now " + describe(problem, world->current);
}

}  // namespace

CheckedBelief::CheckedBelief(std::shared_ptr<const Problem> problem, Ptr belief, Ptr oracle)
    : problem_(std::move(problem)),
      belief_(std::move(belief)),
      oracle_(std::move(oracle)),
      proved_(problem_->facts()) {}

void CheckedBelief::fail(const std::string& contradiction) const {
  throw std::logic_error(contradiction + "; history:" + (history_.empty() ? " none" : history_));
}

template <class Answer>
void CheckedBelief::compare(const Answer& answer, const Answer& expected,
                            const std::function<std::string()>& query) const {
  if (answer == expected) return;
  fail(query() + " is " + describe(*problem_, answer) + ", but should be " + describe(*problem_, expected));
}

bool CheckedBelief::consistent() const {
  const bool answer = belief_->consistent();
  compare(answer, oracle_->consistent(), [] { return "consistent()"; });
  return answer;
}

bool CheckedBelief::entails(Formula f, const std::vector<Literal>& assuming) const {
  const bool answer = belief_->entails(f, assuming);
  compare(answer, oracle_->entails(f, assuming),
          [&] { return "entails(" + describe(*problem_, f) + ", " + describe(*problem_, assuming) + ")"; });
  if (answer && assuming.empty()) {
    const FormulaPool& formulas = problem_->formulas;
    const bool conjunction = formulas.kind(f) == FormulaPool::Kind::Conjunction;
    for (Formula part : conjunction ? formulas.parts(f) : std::vector<Formula>{f}) {
      if (formulas.kind(part) == FormulaPool::Kind::Literal) proved_.insert(formulas.literal(part));
    }
  }
  return answer;
}

LiteralSet CheckedBelief::known() const {
  LiteralSet known = belief_->known();
  for (int code = 0; code < 2 * problem_->facts(); ++code) {
    const Literal l = Literal::from_code(code);
    if (known.contains(l) && !oracle_->entails(l)) {
      fail("known() contains " + describe(*problem_, l) + ", which is not entailed");
    }
    if (!known.contains(l) && proved_.contains(l)) {
      fail("known() lacks " + describe(*problem_, l) + ", which entails() has proved");
    }
  }
  return known;
}

Belief::Ptr CheckedBelief::next(const std::string& step, Ptr belief, Ptr oracle) const {
  auto result = std::make_shared<CheckedBelief>(problem_, std::move(belief), std::move(oracle));
  result->history_ = history_ + " (" + step + ")";
  return result;
}

Belief::Ptr CheckedBelief::apply(int action) const {
  Ptr belief = belief_->apply(action);
  return next(problem_->actions.at(action).name, std::move(belief), oracle_->apply(action));
}

Belief::Ptr CheckedBelief::observe(Literal literal) const {
  Ptr belief = belief_->observe(literal);
  return next("observe " + describe(*problem_, literal), std::move(belief), oracle_->observe(literal));
}

std::optional<World> CheckedBelief::world(const std::vector<Literal>& preferences,
                                          const std::vector<State>& excluding) const {
  std::optional<World> answer = belief_->world(preferences, excluding);
  compare(answer, oracle_->world(preferences, excluding), [&] {
    std::string query = "world(" + describe(*problem_, preferences);
    for (const State& state : excluding) query += ", not " + describe(*problem_, state);
    return query + ")";
  });
  return answer;
}

std::optional<World> CheckedBelief::witness(Formula f) const {
  std::optional<World> answer = belief_->witness(f);
  compare(answer, oracle_->witness(f), [&] { return "witness(" + describe(*problem_, f) + ")"; });
  return answer;
}

}  // namespace cpor
