// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/sat_solver.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

#include "core/small_stack.hpp"
#include "util/errors.hpp"
#include "util/rng.hpp"

using namespace cpor;

namespace {

using Clauses = std::vector<std::vector<Literal>>;
using Model = std::vector<bool>;

const Literal a(0, true), b(1, true), c(2, true);

struct Solver : SatSolver {
  Solver(int variables, const Clauses& clauses, Deadline& deadline) : SatSolver(variables, 0, deadline) {
    for (const std::vector<Literal>& clause : clauses) add_clause(clause);
  }
};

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
    Solver solver(kVariables, clauses, deadline);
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
  const Solver solver(4, {{~a, b}, {~b, ~c}, {a}}, deadline);
  CHECK(solver.fixed(0) == true);
  CHECK(solver.fixed(1) == true);
  CHECK(solver.fixed(2) == false);
  CHECK_FALSE(solver.fixed(3).has_value());
}

TEST_CASE("the empty clause has no model") {
  Deadline deadline;
  CHECK_FALSE(Solver(1, {{}}, deadline).solve());
}

TEST_CASE("a search polls the deadline often") {
  int polls = 0;
  Deadline deadline([&] { ++polls; }, std::chrono::milliseconds(0));
  CHECK_FALSE(Solver(8 * 7, pigeons(7), deadline).solve());
  CHECK(polls > 10000);
}

TEST_CASE("a search can be stopped at every poll of the deadline and then be repeated") {
  int polls = 0, last = 0;
  Deadline deadline(
      [&] {
        if (++polls == last) throw Interrupted("stop");
      },
      std::chrono::milliseconds(0));
  const auto stop_everywhere = [&](int variables, const Clauses& clauses, bool has_model) {
    last = polls = 0;
    CHECK(Solver(variables, clauses, deadline).solve() == has_model);
    const int all = polls;
    CHECK(all > 1);
    for (last = 1; last <= all; ++last) {
      polls = 0;
      Solver solver(variables, clauses, deadline);
      CHECK_THROWS_AS(solver.solve(), Interrupted);
      CHECK_FALSE((has_model && solver.fixed(0)));
      CHECK(solver.solve() == has_model);
    }
  };
  stop_everywhere(6 * 5, pigeons(5), false);
  stop_everywhere(2, {{a, b}}, true);
}

TEST_CASE("a wide clause needs no deep recursion, whatever the order of its literals") {
  // From the middle of the clause on, the largest literal that is left is always the one on which quicksort divides.
  constexpr int kHalf = 2000;
  std::vector<Literal> clause;
  for (int i = 0; i < kHalf; ++i) clause.emplace_back(2 * i, true);
  for (int i = kHalf; i > 0; --i) clause.emplace_back(2 * i + 1, true);
  on_small_stack(64, [&] {
    Deadline deadline;
    CHECK(Solver(2 * kHalf + 2, {clause}, deadline).solve());
  });
}

TEST_CASE("more variables than a clause of the solver can have literals are an error") {
  Deadline deadline;
  CHECK_THROWS_AS(SatSolver((1 << 27) - 1, 1, deadline), std::length_error);
}
