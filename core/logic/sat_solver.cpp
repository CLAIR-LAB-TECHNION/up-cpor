// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/sat_solver.hpp"

#include <minisat/core/Solver.h>

#include <cstdint>

namespace cpor {

namespace {

Minisat::Lit to_minisat(Literal l) { return Minisat::mkLit(l.fact(), !l.value()); }

}  // namespace

class SatSolver::Engine : public Minisat::Solver {
 public:
  /// Decides the variables from now on in the order of `order`, each first with the value it has there.
  ///
  /// The first model found is then the most preferred one: a variable that differs from its preferred value was not
  /// decided but implied, and only by decisions on variables before it in the order, because a decision always takes
  /// the first variable without a value.
  void fix_decisions(const std::vector<Literal>& order) {
    double rank = 0;
    for (Literal l : order) {
      activity[l.fact()] = --rank;
      setPolarity(l.fact(), Minisat::lbool(!l.value()));
    }
    var_inc = 0;  // conflicts no longer change the order
    rebuildOrderHeap();
  }
};

SatSolver::SatSolver(int variables, int auxiliary, Deadline& deadline)
    : engine_(std::make_unique<Engine>()), variables_(variables), deadline_(deadline) {
  for (int v = 0; v < variables + auxiliary; ++v) engine_->newVar(Minisat::l_Undef, v < variables);
}

SatSolver::SatSolver(SatSolver&&) noexcept = default;

SatSolver::~SatSolver() = default;

void SatSolver::add_clause(const std::vector<Literal>& literals) {
  Minisat::vec<Minisat::Lit> clause;
  for (Literal l : literals) clause.push(to_minisat(l));
  engine_->addClause_(clause);
}

std::optional<bool> SatSolver::fixed(int variable) const {
  const Minisat::lbool value = engine_->value(variable);
  if (value == Minisat::l_Undef) return std::nullopt;
  return value == Minisat::l_True;
}

bool SatSolver::solve() { return search(); }

bool SatSolver::solve_preferring(const std::vector<Literal>& preferences) {
  std::vector<Literal> order;
  std::vector<bool> placed(variables_);
  for (Literal l : preferences) {
    if (!placed[l.fact()]) order.push_back(l);
    placed[l.fact()] = true;
  }
  for (int v = 0; v < variables_; ++v) {
    if (!placed[v]) order.emplace_back(v, false);
  }
  engine_->fix_decisions(order);
  return search();
}

bool SatSolver::search() {
  // The search starts again after each budget, so the budgets have to grow for it to end at all. How long a conflict
  // takes depends on the clauses, so the number of implied values is limited as well.
  for (std::int64_t conflicts = 1000;; conflicts += conflicts / 10) {
    deadline_.check();
    engine_->setConfBudget(conflicts);
    engine_->setPropBudget(1000 * conflicts);
    const Minisat::lbool result = engine_->solveLimited({});
    if (result != Minisat::l_Undef) return result == Minisat::l_True;
  }
}

bool SatSolver::value(int variable) const { return engine_->modelValue(variable) == Minisat::l_True; }

}  // namespace cpor
