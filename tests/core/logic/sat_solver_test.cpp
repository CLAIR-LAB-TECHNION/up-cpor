// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/sat_solver.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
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
  Solver(int variables, const Clauses& clauses, Deadline& deadline) : SatSolver(variables, deadline) {
    for (const std::vector<Literal>& clause : clauses) add_clause(clause);
  }

  using SatSolver::solve;
  bool solve(Literal assumption) { return solve(assumption, std::numeric_limits<std::int32_t>::max()).value(); }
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
    if (round % 2 == 0) solver.solve();
    REQUIRE(solver.solve_preferring(preferences) == !models.empty());
    if (!models.empty()) REQUIRE(model_of(solver, kVariables) == preferred(models, preferences));
    REQUIRE(solver.solve() == !models.empty());
    if (!models.empty()) REQUIRE(satisfies(model_of(solver, kVariables), clauses));
    if (models.empty()) ++unsatisfiable;
  }
  CHECK(unsatisfiable > 100);
}

TEST_CASE("a search with an assumption is one with other clauses, and leaves nothing behind for the next") {
  constexpr int kVariables = 7;
  Rng rng(2);
  Deadline deadline;
  const auto random_clauses = [&](std::uint64_t most) {
    Clauses clauses;
    for (std::uint64_t i = 0, n = rng.below(most); i < n; ++i) {
      clauses.emplace_back();
      for (int k = 0; k < 3; ++k) clauses.back().push_back({static_cast<int>(rng.below(kVariables)), rng.coin()});
    }
    return clauses;
  };
  int with_model = 0, without = 0;
  for (int round = 0; round < 200; ++round) {
    const Clauses always = random_clauses(20);
    const bool possible = !models_of(kVariables, always).empty();
    Solver solver(kVariables, always, deadline);
    for (int question = 0; question < 20; ++question) {
      const Literal asked(kVariables + question, true);  // its clauses hold only together with it
      Clauses all = always;
      solver.add_auxiliary(1);
      for (std::vector<Literal>& clause : random_clauses(30)) {
        all.push_back(clause);
        clause.push_back(~asked);
        solver.add_clause(clause);
      }
      const bool expected = !models_of(kVariables, all).empty();
      REQUIRE(solver.solve(asked) == expected);
      if (expected) REQUIRE(satisfies(model_of(solver, kVariables), all));
      REQUIRE(solver.solve() == possible);
      ++(expected ? with_model : without);
    }
  }
  CHECK(with_model > 500);
  CHECK(without > 500);
}

TEST_CASE("a search with a limit gives the right answer or none") {
  Deadline deadline;
  Solver hard(8 * 7 + 1, pigeons(7), deadline), easy(2, {}, deadline);
  CHECK_FALSE(hard.solve(Literal(8 * 7, true), 10).has_value());
  CHECK_FALSE(hard.solve());  // has no limit
  CHECK_FALSE(easy.solve(a, 0).has_value());
  CHECK(easy.solve());
  CHECK_FALSE(easy.solve(a, 0).has_value());
  CHECK(easy.solve_preferring({b}));

  Rng rng(3);
  int answers = 0, none = 0;
  for (int round = 0; round < 300; ++round) {
    Clauses clauses;
    for (int i = 0; i < 100; ++i) {
      clauses.emplace_back();
      for (int k = 0; k < 3; ++k) clauses.back().push_back({static_cast<int>(rng.below(25)), rng.coin()});
    }
    const std::optional<bool> answer = Solver(25, clauses, deadline).solve(a, 5);
    if (answer) REQUIRE(*answer == Solver(25, clauses, deadline).solve(a));
    ++(answer ? answers : none);
  }
  CHECK(answers > 50);
  CHECK(none > 50);
}

TEST_CASE("the value to try first is only a start") {
  Deadline deadline;
  Solver solver(2, {}, deadline);
  solver.try_first(a);
  CHECK(solver.solve());
  CHECK(solver.value(0));
  CHECK(solver.solve(~a));
  CHECK(solver.solve());
  CHECK_FALSE(solver.value(0));  // as the last search left it
  CHECK(solver.solve_preferring({b}));
  solver.try_first(a);
  CHECK(solver.solve());
  CHECK_FALSE(solver.value(0));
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
  const auto stop_everywhere = [&](int variables, const Clauses& clauses, std::optional<Literal> assumption,
                                   bool has_model) {
    const auto solve = [&](Solver& solver) { return assumption ? solver.solve(*assumption) : solver.solve(); };
    last = polls = 0;
    Solver undisturbed(variables, clauses, deadline);
    CHECK(solve(undisturbed) == has_model);
    const int all = polls;
    CHECK(all > 1);
    for (last = 1; last <= all; ++last) {
      polls = 0;
      Solver solver(variables, clauses, deadline);
      CHECK_THROWS_AS(solve(solver), Interrupted);
      CHECK_FALSE((has_model && solver.fixed(0)));
      CHECK(solve(solver) == has_model);
      CHECK(solver.solve() == (has_model || assumption));
    }
  };
  stop_everywhere(6 * 5, pigeons(5), std::nullopt, false);
  stop_everywhere(2, {{a, b}}, std::nullopt, true);

  Clauses only_if_asked = pigeons(5);
  const Literal asked(6 * 5, true);
  for (std::vector<Literal>& clause : only_if_asked) clause.push_back(~asked);
  stop_everywhere(6 * 5 + 1, only_if_asked, asked, false);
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
  SatSolver solver(1, deadline);
  CHECK_THROWS_AS(solver.add_auxiliary((1 << 27) - 1), std::length_error);
}
