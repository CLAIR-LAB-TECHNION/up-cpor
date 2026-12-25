// SPDX-License-Identifier: GPL-3.0-or-later
#include "belief/initial_belief.hpp"

#include <utility>

#include "logic/sat_solver.hpp"
#include "model/transition.hpp"

namespace cpor {

class InitialBelief::Search {
 public:
  Search(const InitialBelief& belief, const Cnf& query)
      : facts_(belief.known_.facts()), solver_(facts_, query.variables - facts_, belief.run_->deadline) {
    for (int p = 0; p < facts_; ++p) {
      if (const std::optional<bool> value = belief.known_.value(p)) solver_.add_clause({Literal(p, *value)});
    }
    for (const InitialBelief* b = &belief; b != nullptr; b = b->base_.get()) add(b->added_);
    add(query);
  }

  SatSolver& solver() { return solver_; }

  State state() const {
    State state(facts_);
    for (int p = 0; p < facts_; ++p) state.assign({p, solver_.value(p)});
    return state;
  }

 private:
  void add(const Cnf& cnf) {
    for (const std::vector<Literal>& clause : cnf.clauses) solver_.add_clause(clause);
  }

  int facts_;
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
  const std::optional<State>& example = base_->example_;
  if (example && holds(formulas, f, *example)) example_ = example;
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
  if (example_ && holds(formulas, f, *example_)) return true;
  const ScopedTimer timer(run_->metrics, "sat");
  Cnf query{added_.variables, {}};
  query.require(formulas, f);
  Search search(*this, query);
  if (!search.solver().solve()) return false;
  example_ = search.state();
  return true;
}

std::optional<State> InitialBelief::preferred_state(const FormulaPool& formulas, Formula f,
                                                    const std::vector<Literal>& preferences,
                                                    const std::vector<State>& excluding) const {
  const ScopedTimer timer(run_->metrics, "sat");
  Cnf query{added_.variables, {}};
  query.require(formulas, f);
  for (const State& state : excluding) {
    std::vector<Literal> differs;
    differs.reserve(state.facts());
    for (int p = 0; p < state.facts(); ++p) differs.emplace_back(p, !state[p]);
    query.clauses.push_back(std::move(differs));
  }
  Search search(*this, query);
  if (!search.solver().solve_preferring(preferences)) return std::nullopt;
  return search.state();
}

}  // namespace cpor
