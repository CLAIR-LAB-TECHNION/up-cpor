// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/regression_belief.hpp"

#include <cstdint>
#include <string>
#include <utility>

#include "model/transition.hpp"

namespace cpor {

/// What all beliefs of one problem share.
struct RegressionBelief::Shared {
  std::shared_ptr<const Problem> problem;
  std::shared_ptr<Run> run;
  FormulaPool formulas;
  std::vector<std::weak_ptr<Regressed>> regressed;  // what apply() built, also for beliefs that were destroyed since
  std::size_t next_drop = 0;                        // the size at which drop_unused() acts again

  std::size_t size() const { return formulas.size() + regressed.size(); }

  /// Drops what only destroyed beliefs used if the size has doubled since the last time.
  void drop_unused() {
    if (size() < next_drop) return;
    std::vector<Regressed*> used;
    std::vector<std::weak_ptr<Regressed>> of_living;
    for (const std::weak_ptr<Regressed>& entry : regressed) {
      if (entry.expired()) continue;
      used.push_back(entry.lock().get());
      of_living.push_back(entry);
    }
    formulas.keep_only(problem->formulas.size(), used);
    regressed = std::move(of_living);
    next_drop = 2 * size();
  }
};

/// One call of the interface: checks the deadline, takes the time, and forgets the formulas that the call added to the
/// pool unless they are kept.
class RegressionBelief::Operation {
 public:
  explicit Operation(const RegressionBelief& belief)
      : timer_(belief.shared_->run->metrics, "belief"),
        formulas_(belief.shared_->formulas),
        size_before_(formulas_.size()) {
    belief.shared_->run->deadline.check();
  }
  Operation(const Operation&) = delete;
  Operation& operator=(const Operation&) = delete;
  ~Operation() {
    if (!keep_) formulas_.truncate(size_before_);
  }

  void keep_formulas() { keep_ = true; }

 private:
  ScopedTimer timer_;
  FormulaPool& formulas_;
  std::size_t size_before_;
  bool keep_ = false;
};

RegressionBelief::RegressionBelief(const std::shared_ptr<const Problem>& problem, const std::shared_ptr<Run>& run)
    : shared_(std::make_shared<Shared>(Shared{problem, run, problem->formulas, {}})),
      initial_(std::make_shared<InitialBelief>(*problem, run)),
      known_(initial_->known()) {
  Regressed unchanged;
  unchanged.reserve(problem->facts());
  for (int p = 0; p < problem->facts(); ++p) unchanged.emplace_back(Literal(p, true));
  regressed_ = std::make_shared<const Regressed>(std::move(unchanged));
}

Formula RegressionBelief::through_history(Formula f, FormulaPool::Memo& memo) const {
  return shared_->formulas.substitute(
      f,
      [&](int fact) {
        const std::optional<bool> value = known_.value(fact);
        return value ? Formula(*value) : (*regressed_)[fact];
      },
      memo);
}

Formula RegressionBelief::at_start(Formula f) const {
  FormulaPool::Memo memo;
  return shared_->formulas.simplify(through_history(f, memo), initial_->known());
}

void RegressionBelief::learn(Formula f) const {
  const FormulaPool& formulas = shared_->formulas;
  const bool is_conjunction = formulas.kind(f) == FormulaPool::Kind::Conjunction;
  for (Formula part : is_conjunction ? formulas.parts(f) : std::vector<Formula>{f}) {
    if (formulas.kind(part) == FormulaPool::Kind::Literal) known_.insert(formulas.literal(part));
  }
}

void RegressionBelief::trace(const std::string& query, Formula f, const std::vector<Literal>& literals,
                             bool answer) const {
  const Trace& trace = shared_->run->trace;
  if (!trace.shows(TraceLevel::Queries)) return;
  const std::vector<int> tokens = shared_->formulas.to_postfix(f);
  std::vector<std::int64_t> codes;
  codes.reserve(literals.size());
  for (Literal l : literals) codes.push_back(l.code());
  trace.emit(TraceLevel::Queries, query,
             {{"formula", std::vector<std::int64_t>(tokens.begin(), tokens.end())},
              {"literals", std::move(codes)},
              {"answer", std::int64_t{answer}}});
}

bool RegressionBelief::consistent() const {
  const Operation operation(*this);
  const bool consistent = initial_->possible(shared_->formulas, Formula(true));
  trace("consistent", Formula(true), {}, consistent);
  return consistent;
}

bool RegressionBelief::entails(Formula f, const std::vector<Literal>& assuming) const {
  const Operation operation(*this);
  std::vector<Formula> refuting(assuming.begin(), assuming.end());
  refuting.push_back(~f);
  FormulaPool& formulas = shared_->formulas;
  const bool entailed = !initial_->possible(formulas, at_start(formulas.conjunction(std::move(refuting))));
  if (entailed && assuming.empty()) learn(f);
  trace("entails", f, assuming, entailed);
  return entailed;
}

Belief::Ptr RegressionBelief::apply(int action) const {
  Operation operation(*this);
  FormulaPool& formulas = shared_->formulas;
  const Action& a = shared_->problem->actions.at(action);
  auto next = std::make_shared<RegressionBelief>(*this);
  next->known_ = progress(formulas, a, known_);
  std::shared_ptr<Regressed> regressed;  // copied only if a fact comes to depend on hidden facts
  FormulaPool::Memo action_memo;
  FormulaPool::Memo history_memo;
  for (const Write& write : a.writes) {
    if (next->known_.value(write.fact)) continue;
    const Formula before = regress(formulas, a, Literal(write.fact, true), action_memo);
    const Formula start = through_history(before, history_memo);
    if (formulas.kind(start) == FormulaPool::Kind::Constant) {
      next->known_.insert({write.fact, start == Formula(true)});
      continue;
    }
    if (!regressed) regressed = std::make_shared<Regressed>(*regressed_);
    // The next actions put it into the formulas of the facts that depend on this one.
    (*regressed)[write.fact] = formulas.as_one_part(start);
  }
  if (regressed) {
    shared_->regressed.push_back(regressed);
    next->regressed_ = std::move(regressed);
    operation.keep_formulas();
    shared_->drop_unused();
  }
  return next;
}

Belief::Ptr RegressionBelief::observe(Literal literal) const {
  const Operation operation(*this);
  FormulaPool& formulas = shared_->formulas;
  const Formula start = at_start(literal);
  auto next = std::make_shared<RegressionBelief>(*this);
  next->known_.insert(literal);
  if (start == Formula(true)) return next;
  next->initial_ = std::make_shared<InitialBelief>(initial_, formulas, start);
  if (next->initial_->known() == initial_->known()) return next;
  FormulaPool::Memo memo;
  for (int p = 0; p < next->known_.facts(); ++p) {
    if (next->known_.value(p)) continue;
    const Formula value = formulas.simplify((*regressed_)[p], next->initial_->known(), memo);
    if (formulas.kind(value) == FormulaPool::Kind::Constant) next->known_.insert({p, value == Formula(true)});
  }
  return next;
}

std::optional<World> RegressionBelief::world(const std::vector<Literal>& preferences,
                                             const std::vector<State>& excluding) const {
  const Operation operation(*this);
  std::optional<State> initial = initial_->preferred_state(shared_->formulas, Formula(true), preferences, excluding);
  trace("world", Formula(true), preferences, initial.has_value());
  if (!initial) return std::nullopt;
  return world_from(std::move(*initial));
}

std::optional<World> RegressionBelief::witness(Formula f) const {
  const Operation operation(*this);
  std::optional<State> initial = initial_->preferred_state(shared_->formulas, at_start(~f), {}, {});
  trace("witness", f, {}, initial.has_value());
  if (!initial) {
    learn(f);
    return std::nullopt;
  }
  return world_from(std::move(*initial));
}

World RegressionBelief::world_from(State initial) const {
  State now = initial;
  FormulaPool::Memo memo;
  const auto initial_value = [&](int fact) { return Formula(initial[fact]); };
  for (int p = 0; p < initial.facts(); ++p) {
    if (const std::optional<bool> value = known_.value(p)) {
      now.assign({p, *value});
    } else {
      now.assign({p, shared_->formulas.substitute((*regressed_)[p], initial_value, memo) == Formula(true)});
    }
  }
  return {std::move(initial), std::move(now)};
}

}  // namespace cpor
