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
  const Formula both = formulas.conjunction({p, q});
  CHECK(written(formulas.disjunction({both, formulas.conjunction({~both, r})})) ==
        "(#2=(p and q(a)) or (r and not #2))");
  CHECK(written(formulas.conjunction({formulas.disjunction({both, r}), formulas.disjunction({both, ~r})})) ==
        "((not r or #3=(p and q(a))) and (r or #3))");
}

TEST_CASE("an action does not write a fact if the conditions of all effects on it are contradictions") {
  Problem problem({"p", "q"});
  const Literal p(0, true), q(1, true);
  const Formula never = problem.formulas.conjunction({p, ~p});
  problem.add_action("a", Formula(true), {{never, p}, {never, ~p}, {never, q}, {Formula(true), ~q}});
  const std::vector<Write>& writes = problem.actions.front().writes;
  REQUIRE(writes.size() == 1);
  CHECK(writes.front().fact == q.fact());
  CHECK(writes.front().add == Formula(false));
  CHECK(writes.front().del == Formula(true));
}
