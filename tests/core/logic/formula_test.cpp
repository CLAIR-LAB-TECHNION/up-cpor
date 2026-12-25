// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/formula.hpp"

#include <doctest/doctest.h>

#include <stdexcept>

using namespace cpor;
using Kind = FormulaPool::Kind;

namespace {

const Literal p(0, true), q(1, true), r(2, true);

std::optional<bool> value(const FormulaPool& pool, Formula f, const LiteralSet& known) {
  return pool.evaluate(f, [&](int fact) -> std::optional<bool> {
    if (known.contains({fact, true})) return true;
    if (known.contains({fact, false})) return false;
    return std::nullopt;
  });
}

LiteralSet set_of(std::initializer_list<Literal> literals) {
  LiteralSet set(3);
  for (Literal l : literals) set.insert(l);
  return set;
}

}  // namespace

TEST_CASE("a literal's codes and negation") {
  CHECK(Literal::from_code(p.code()) == p);
  CHECK(Literal::from_code((~q).code()) == ~q);
  CHECK((~q).fact() == 1);
  CHECK_FALSE((~q).value());
  CHECK(~~q == q);
}

TEST_CASE("formulas with the same structure are the same formula") {
  FormulaPool pool(3);
  const Formula f = pool.conjunction({p, q});
  CHECK(pool.conjunction({q, p, q}) == f);
  CHECK(pool.conjunction({pool.conjunction({p, q}), p}) == f);
  CHECK(pool.conjunction({f, r}) == pool.conjunction({p, q, r}));
  CHECK(pool.disjunction({p, q}) != f);
  CHECK(pool.size() == 4 + 3);
}

TEST_CASE("constants and contradictions are simplified away") {
  FormulaPool pool(3);
  CHECK(pool.conjunction({}) == Formula(true));
  CHECK(pool.disjunction({}) == Formula(false));
  CHECK(pool.conjunction({p}) == Formula(p));
  CHECK(pool.conjunction({p, Formula(true)}) == Formula(p));
  CHECK(pool.conjunction({p, Formula(false)}) == Formula(false));
  CHECK(pool.disjunction({p, Formula(true)}) == Formula(true));
  CHECK(pool.conjunction({p, q, ~p}) == Formula(false));
  CHECK(pool.disjunction({p, ~p}) == Formula(true));
}

TEST_CASE("negation pushes to the literals") {
  FormulaPool pool(3);
  const Formula f = pool.conjunction({p, pool.disjunction({q, ~r})});
  CHECK(pool.kind(f) == Kind::Conjunction);
  CHECK(pool.kind(~f) == Kind::Disjunction);
  CHECK(~f == pool.disjunction({~p, pool.conjunction({~q, r})}));
  CHECK(~~f == f);
  CHECK(pool.kind(~Formula(p)) == Kind::Literal);
  CHECK(pool.literal(~Formula(p)) == ~p);
  CHECK(pool.kind(Formula(false)) == Kind::Constant);
  CHECK(pool.parts(pool.disjunction({p, ~q})) == std::vector<Formula>{p, ~q});
  CHECK(pool.parts(p).empty());
}

TEST_CASE("three-valued evaluation") {
  FormulaPool pool(3);
  const LiteralSet known = set_of({p, ~q});  // r is unknown
  CHECK(value(pool, Formula(true), known) == true);
  CHECK(value(pool, p, known) == true);
  CHECK(value(pool, q, known) == false);
  CHECK(value(pool, ~r, known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({p, r}), known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({q, r}), known) == false);
  CHECK(value(pool, pool.disjunction({p, r}), known) == true);
  CHECK(value(pool, pool.disjunction({q, r}), known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({r, pool.disjunction({q, ~p})}), known) == false);
}

TEST_CASE("simplifying under known literals") {
  FormulaPool pool(3);
  const Formula f = pool.disjunction({pool.conjunction({p, q}), r});
  CHECK(pool.simplify(f, set_of({p})) == pool.disjunction({q, r}));
  CHECK(pool.simplify(f, set_of({~q})) == Formula(r));
  CHECK(pool.simplify(f, set_of({r})) == Formula(true));
  CHECK(pool.simplify(f, set_of({})) == f);
}

TEST_CASE("substitution replaces both signs and is remembered by the memo") {
  FormulaPool pool(3);
  int calls = 0;
  FormulaPool::Memo memo;
  const auto swap = [&](int fact) {
    ++calls;
    return fact == 0 ? Formula(pool.conjunction({q, r})) : Formula(Literal(fact, false));
  };
  const Formula f = pool.conjunction({~p, q});
  CHECK(pool.substitute(f, swap, memo) == pool.conjunction({pool.disjunction({~q, ~r}), ~q}));
  CHECK(pool.substitute(~f, swap, memo) == pool.disjunction({pool.conjunction({q, r}), q}));
  CHECK(calls == 2);
}

TEST_CASE("conjunctions of literals are recognised") {
  FormulaPool pool(3);
  CHECK(pool.as_literals(Formula(true)) == std::vector<Literal>{});
  CHECK(pool.as_literals(~q) == std::vector<Literal>{~q});
  CHECK(pool.as_literals(pool.conjunction({r, ~q})) == std::vector<Literal>{~q, r});
  CHECK_FALSE(pool.as_literals(Formula(false)));
  CHECK_FALSE(pool.as_literals(pool.disjunction({p, q})));
  CHECK_FALSE(pool.as_literals(pool.conjunction({p, pool.disjunction({q, r})})));
}

TEST_CASE("the facts of a formula") {
  FormulaPool pool(3);
  CHECK(pool.facts_of(pool.disjunction({r, pool.conjunction({~p, r})})) == std::vector<int>{0, 2});
  CHECK(pool.facts_of(Formula(false)).empty());
}

TEST_CASE("postfix notation") {
  FormulaPool pool(3);
  const auto AND = &FormulaPool::conjunction_token, OR = &FormulaPool::disjunction_token;
  const int P = p.code(), Q = q.code(), R = r.code();
  const Formula f = pool.from_postfix({P, Q, AND(2), R, OR(2), FormulaPool::kNot});
  CHECK(f == ~pool.disjunction({pool.conjunction({p, q}), r}));
  for (Formula g : {f, ~f, Formula(true), Formula(false), Formula(~q)})
    CHECK(pool.from_postfix(pool.to_postfix(g)) == g);
  CHECK(pool.from_postfix({P, Q, R, OR(3)}) == pool.disjunction({p, q, r}));
  CHECK_THROWS_AS(pool.from_postfix({}), std::invalid_argument);
  CHECK_THROWS_AS(pool.from_postfix({P, Q}), std::invalid_argument);
  CHECK_THROWS_AS(pool.from_postfix({P, AND(2)}), std::invalid_argument);
  CHECK_THROWS_AS(pool.from_postfix({6}), std::invalid_argument);
}

TEST_CASE("postfix notation names the parts that earlier tokens completed") {
  FormulaPool pool(3);
  const auto AND = &FormulaPool::conjunction_token, OR = &FormulaPool::disjunction_token;
  const auto part = [](int token, bool value) { return Literal(3 + token, value).code(); };
  const int P = p.code(), Q = q.code(), R = r.code();
  const Formula both = pool.conjunction({p, q});
  // (p and q) if and only if r, with p and q written once
  CHECK(pool.from_postfix({P, Q, AND(2), (~r).code(), OR(2), part(2, false), R, OR(2), AND(2)}) ==
        pool.conjunction({pool.disjunction({both, ~r}), pool.disjunction({~both, r})}));
  CHECK(pool.from_postfix({P, part(0, true), AND(2)}) == Formula(p));
  CHECK_THROWS_AS(pool.from_postfix({P, part(1, true), AND(2)}), std::invalid_argument);
}

TEST_CASE("truncating forgets the newer formulas only") {
  FormulaPool pool(3);
  const Formula kept = pool.conjunction({p, q});
  const std::size_t size = pool.size();
  const Formula dropped = pool.conjunction({p, r});
  pool.disjunction({dropped, kept});
  pool.truncate(size);
  CHECK(pool.size() == size);
  CHECK(pool.conjunction({p, q}) == kept);
  CHECK(pool.conjunction({q, r}) == dropped);  // the place is free again
  CHECK(pool.parts(dropped) == std::vector<Formula>{q, r});
}

TEST_CASE("a deep formula needs no recursion") {
  FormulaPool pool(3);
  Formula f = p;
  for (int i = 0; i < 200000; ++i) f = i % 2 ? pool.conjunction({f, q}) : pool.disjunction({f, r});
  CHECK(value(pool, f, set_of({p, q, ~r})) == true);
  CHECK(pool.simplify(f, set_of({q, ~r})) == Formula(p));
  CHECK(pool.from_postfix(pool.to_postfix(f)) == f);
  CHECK(pool.facts_of(f).size() == 3);
}
