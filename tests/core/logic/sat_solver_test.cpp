// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/sat_solver.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <utility>

#include "util/errors.hpp"
#include "util/rng.hpp"

using namespace cpor;

namespace {

using Clauses = std::vector<std::vector<Literal>>;
using Model = std::vector<bool>;

const Literal a(0, true), b(1, true), c(2, true);

SatSolver solver_of(int variables, const Clauses& clauses, Deadline& deadline) {
  SatSolver solver(variables, 0, deadline);
  for (const std::vector<Literal>& clause : clauses) solver.add_clause(clause);
  return solver;
}

bool satisfies(const Model& model, const Clauses& clauses) {
  return std::all_of(clauses.begin(), clauses.end(), [&](const std::vector<Literal>& clause) {
    return std::any_of(clause.begin(), clause.end(), [&](Literal l) { return model[l.fact()] == l.value(); });
  });
}

/// All models, those with false for the lowest variables first.
std::vector<Model> models_of(int variables, const Clauses& clauses) {
  std::vector<Model> models;
  for (unsigned bits = 0; bits < (1u << variables); ++bits) {
    Model model;
    for (int v = 0; v < variables; ++v) model.push_back(((bits >> (variables - 1 - v)) & 1) != 0);
    if (satisfies(model, clauses)) models.push_back(model);
  }
  return models;
}

Model preferred(std::vector<Model> models, const std::vector<Literal>& preferences) {
  for (Literal l : preferences) {
    std::stable_partition(models.begin(), models.end(), [&](const Model& m) { return m[l.fact()] == l.value(); });
    const bool first = models.front()[l.fact()];
    models.erase(std::remove_if(models.begin(), models.end(), [&](const Model& m) { return m[l.fact()] != first; }),
                 models.end());
  }
  return models.front();
}

Model model_of(const SatSolver& solver, int variables) {
  Model model;
  for (int v = 0; v < variables; ++v) model.push_back(solver.value(v));
  return model;
}

/// More pigeons than holes: no model, and hard to refute.
Clauses pigeons(int holes) {
  Clauses clauses;
  const auto sits = [&](int pigeon, int hole) { return Literal(pigeon * holes + hole, true); };
  for (int p = 0; p <= holes; ++p) {
    clauses.emplace_back();
    for (int h = 0; h < holes; ++h) clauses.back().push_back(sits(p, h));
    for (int other = 0; other < p; ++other) {
      for (int h = 0; h < holes; ++h) clauses.push_back({~sits(p, h), ~sits(other, h)});
    }
  }
  return clauses;
}

}  // namespace

TEST_CASE("random clauses: models and the preferred model agree with enumeration") {
  constexpr int kVariables = 8;
  Rng rng(1);
  Deadline deadline;
  int unsatisfiable = 0;
  for (int round = 0; round < 2000; ++round) {
    Clauses clauses;
    for (std::uint64_t i = 0, n = rng.below(40); i < n; ++i) {
      clauses.emplace_back();
      for (int k = 0; k < 3; ++k) {
        clauses.back().push_back({static_cast<int>(rng.below(kVariables)), rng.coin()});
      }
    }
    std::vector<Literal> preferences;  // may repeat or contradict each other
    for (std::uint64_t i = 0, n = rng.below(10); i < n; ++i) {
      preferences.push_back({static_cast<int>(rng.below(kVariables)), rng.coin()});
    }
    const std::vector<Model> models = models_of(kVariables, clauses);
    SatSolver solver = solver_of(kVariables, clauses, deadline);
    REQUIRE(solver.solve_preferring(preferences) == !models.empty());
    if (!models.empty()) REQUIRE(model_of(solver, kVariables) == preferred(models, preferences));
    REQUIRE(solver.solve() == !models.empty());
    if (!models.empty()) REQUIRE(satisfies(model_of(solver, kVariables), clauses));
    if (models.empty()) ++unsatisfiable;
  }
  CHECK(unsatisfiable > 100);
}

TEST_CASE("unit propagation fixes values") {
  Deadline deadline;
  const SatSolver solver = solver_of(4, {{~a, b}, {~b, ~c}, {a}}, deadline);
  CHECK(solver.fixed(0) == true);
  CHECK(solver.fixed(1) == true);
  CHECK(solver.fixed(2) == false);
  CHECK_FALSE(solver.fixed(3).has_value());
}

TEST_CASE("the empty clause has no model") {
  Deadline deadline;
  CHECK_FALSE(solver_of(1, {{}}, deadline).solve());
}

TEST_CASE("a search that is stopped gives no verdict and can be repeated") {
  int checks_left = 2;
  Deadline deadline(
      [&] {
        if (--checks_left == 0) throw Interrupted("stop");
      },
      std::chrono::milliseconds(0));
  SatSolver solver = solver_of(8 * 7, pigeons(7), deadline);
  CHECK_THROWS_AS(solver.solve(), Interrupted);  // after the first conflict budget
  CHECK_FALSE(solver.solve());
}

TEST_CASE("the deadline is also polled in a search with few conflicts that each take long") {
  constexpr int kPigeons = 6 * 5, kImplied = 5000;
  int polls = 0;
  Deadline deadline([&] { ++polls; }, std::chrono::milliseconds(0));
  SatSolver solver(kPigeons, kPigeons * kImplied, deadline);
  for (const std::vector<Literal>& clause : pigeons(5)) solver.add_clause(clause);
  for (int v = 0; v < kPigeons; ++v) {
    Literal last(v, false);
    for (int i = 0; i < kImplied; ++i) {
      const Literal next(kPigeons + v * kImplied + i, true);
      solver.add_clause({~last, next});
      last = next;
    }
  }
  CHECK_FALSE(solver.solve());
  CHECK(polls > 1);
}
