// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/initial_belief.hpp"

#include <utility>

#include "logic/sat_solver.hpp"
#include "model/transition.hpp"

namespace cpor {

class InitialBelief::Search {
 public:
  /// Has the clauses of `query` as well, whose auxiliary variables are numbered after those of the belief.
  Search(const InitialBelief& belief, const Cnf& query)
      : facts_(belief.known_.facts()), variables_(facts_), size_(facts_), solver_(facts_, belief.run_->deadline) {
    ++belief.run_->metrics.counts["sat_load"];
    for (Literal l : belief.known_.literals()) add({l});
    for (const InitialBelief* b = &belief; b != nullptr; b = b->base_.get()) add(b->added_);
    add(query);
    size_at_first_ = size_;
  }

  SatSolver& solver() { return solver_; }

  /// Whether one of the states satisfies `f`; no answer if that is hard to find out. After an exception, the search
  /// must not be used any more.
  std::optional<bool> possible(const FormulaPool& formulas, Formula f, const State& tried_first) {
    Cnf question{variables_, {}};
    question.require(formulas, f);
    const Literal asked(question.variables++, true);  // the clauses of the question have to hold only where it is true
    for (std::vector<Literal>& clause : question.clauses) clause.push_back(~asked);
    add(question);
    for (int p = 0; p < facts_; ++p) solver_.try_first({p, tried_first[p]});
    constexpr int kMaxConflicts = 50;
    return solver_.solve(asked, kMaxConflicts);
  }

  /// Whether earlier questions make up more than half of the solver. MiniSat has some work for each of their variables
  /// in every search, and may never remove their clauses.
  bool is_worn() const { return size_ > 2 * size_at_first_; }

  State state() const {
    State state(facts_);
    for (int p = 0; p < facts_; ++p) state.assign({p, solver_.value(p)});
    return state;
  }

 private:
  void add(const std::vector<Literal>& clause) {
    solver_.add_clause(clause);
    size_ += clause.size() + 1;
  }
  void add(const Cnf& cnf) {
    if (cnf.variables > variables_) {
      solver_.add_auxiliary(cnf.variables - variables_);
      size_ += cnf.variables - variables_;
      variables_ = cnf.variables;
    }
    for (const std::vector<Literal>& clause : cnf.clauses) add(clause);
  }

  int facts_;
  int variables_;
  std::size_t size_;  // the number of variables, clauses and literals
  std::size_t size_at_first_;
  SatSolver solver_;
};

InitialBelief::InitialBelief(const Problem& problem, std::shared_ptr<Run> run)
    : run_(std::move(run)), added_{problem.facts(), {}}, known_(problem.initial.known) {
  for (Formula f : problem.initial.constraints) added_.require(problem.formulas, f);
  for (const std::vector<Literal>& oneof : problem.initial.oneofs) added_.require_exactly_one(oneof);
  propagate();
}

InitialBelief::InitialBelief(Ptr base, const FormulaPool& formulas, Formula f)
    : run_(base->run_), base_(std::move(base)), added_{base_->added_.variables, {}}, known_(base_->known_) {
  added_.require(formulas, f);
  propagate();
  base_->search_.reset();
  base_->is_newest_ = false;
  for (const State& example : base_->examples_) {
    if (holds(formulas, f, example)) examples_.push_back(example);
  }
  next_example_ = examples_.size() % kExamples;
}

InitialBelief::~InitialBelief() {
  // Frees a long chain of bases without recursion.
  while (base_ && base_.use_count() == 1) base_ = std::move(base_->base_);
}

void InitialBelief::propagate() {
  Search search(*this, {added_.variables, {}});
  for (int p = 0; p < known_.facts(); ++p) {
    if (const std::optional<bool> value = search.solver().fixed(p)) known_.insert({p, *value});
  }
}

bool InitialBelief::possible(const FormulaPool& formulas, Formula f) const {
  if (f == Formula(false)) return false;
  for (const State& example : examples_) {
    if (holds(formulas, f, example)) return true;
  }
  const ScopedTimer timer(run_->metrics, "sat");
  std::optional<State> state = find(formulas, f);
  if (!state) return false;
  if (next_example_ < examples_.size()) {
    examples_[next_example_] = std::move(*state);
  } else {
    examples_.push_back(std::move(*state));
  }
  next_example_ = (next_example_ + 1) % kExamples;
  return true;
}

std::optional<State> InitialBelief::find(const FormulaPool& formulas, Formula f) const {
  State tried_first(known_.facts());
  if (next_example_ > 0) {
    const bool opposite = next_example_ == 1;
    for (int p = 0; p < known_.facts(); ++p) tried_first.assign({p, examples_.back()[p] != opposite});
  }
  std::unique_ptr<Search> kept = std::move(search_);
  if (!kept) kept = std::make_unique<Search>(*this, Cnf{added_.variables, {}});
  const std::optional<bool> result = kept->possible(formulas, f, tried_first);
  std::optional<State> state;
  if (result == true) state = kept->state();
  if (is_newest_ && !kept->is_worn()) search_ = std::move(kept);
  if (result) return state;

  // The values that were tried first, or what the solver learned to decide first, can lead into a hard part of the
  // problem that a new solver avoids.
  Cnf query{added_.variables, {}};
  query.require(formulas, f);
  Search search(*this, query);
  if (search.solver().solve()) state = search.state();
  return state;
}

std::optional<State> InitialBelief::preferred_state(const FormulaPool& formulas, Formula f,
                                                    const std::vector<Literal>& preferences,
                                                    const std::vector<State>& excluding) const {
  if (f == Formula(false)) return std::nullopt;
  const ScopedTimer timer(run_->metrics, "sat");
  Cnf query{added_.variables, {}};
  query.require(formulas, f);
  for (const State& state : excluding) {
    std::vector<Literal> differs;
    differs.reserve(known_.facts());
    for (int p = 0; p < known_.facts(); ++p) differs.emplace_back(p, !state[p]);
    query.clauses.push_back(std::move(differs));
  }
  Search search(*this, query);
  if (!search.solver().solve_preferring(preferences)) return std::nullopt;
  return search.state();
}

}  // namespace cpor
