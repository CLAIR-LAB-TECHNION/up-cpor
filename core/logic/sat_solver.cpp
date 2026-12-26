// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/sat_solver.hpp"

#include <minisat/core/Solver.h>

#include "util/narrow.hpp"

namespace cpor {

namespace {

Minisat::Lit to_minisat(Literal l) { return Minisat::mkLit(l.fact(), !l.value()); }

}  // namespace

class SatSolver::Engine : public Minisat::Solver {
 public:
  explicit Engine(Deadline& deadline) : deadline_(deadline) {}

  /// Whether the clauses have a model. An exception from the deadline leaves them ready for another search.
  bool search() {
    try {
      return solve();
    } catch (...) {
      cancelUntil(0);
      throw;
    }
  }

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

 private:
  /// Throws an exception when the search has to stop.
  bool withinBudget() const override {
    deadline_.check();
    return true;
  }

  Deadline& deadline_;
};

SatSolver::SatSolver(int variables, int auxiliary, Deadline& deadline)
    : engine_(std::make_unique<Engine>(deadline)), variables_(variables) {
  // MiniSat stores the size of a clause, which is at most the number of variables, in 27 bits.
  const int all = narrow<int, 27>(variables + static_cast<std::size_t>(auxiliary));
  for (int v = 0; v < all; ++v) engine_->newVar(Minisat::l_Undef, v < variables);
}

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

bool SatSolver::solve() { return engine_->search(); }

bool SatSolver::solve_preferring(const std::vector<Literal>& preferences) {
  std::vector<Literal> order;
  std::vector<bool> placed(variables_);
  for (Literal l : preferences) {
    if (!placed.at(l.fact())) order.push_back(l);
    placed[l.fact()] = true;
  }
  for (int v = 0; v < variables_; ++v) {
    if (!placed[v]) order.emplace_back(v, false);
  }
  engine_->fix_decisions(order);
  return engine_->search();
}

bool SatSolver::value(int variable) const { return engine_->modelValue(variable) == Minisat::l_True; }

}  // namespace cpor
