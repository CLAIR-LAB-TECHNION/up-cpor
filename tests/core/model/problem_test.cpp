// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/problem.hpp"

#include <doctest/doctest.h>

using namespace cpor;

TEST_CASE("a formula is written with the names of the facts") {
  Problem problem({"p", "q(a)", "r"});
  FormulaPool& formulas = problem.formulas;
  const Literal p(0, true), q(1, true), r(2, true);
  const auto written = [&](Formula f) { return text(problem, formulas, f); };
  CHECK(written(Formula(true)) == "true");
  CHECK(written(Formula(false)) == "false");
  CHECK(written(~q) == "not q(a)");
  CHECK(written(formulas.conjunction({p, formulas.disjunction({~q, r})})) == "(p and (not q(a) or r))");
  CHECK(written(~formulas.conjunction({p, q, r})) == "(not p or not q(a) or not r)");
}
