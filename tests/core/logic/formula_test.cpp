// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/formula.hpp"

#include <doctest/doctest.h>

#include <stdexcept>

#include "core/allocations.hpp"
#include "oracles/random_problems.hpp"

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
  CHECK(~~Formula(p) == Formula(p));
  CHECK(pool.kind(~Formula(p)) == Kind::Literal);
  CHECK(pool.literal(~Formula(p)) == ~p);
  CHECK(pool.kind(Formula(false)) == Kind::Constant);
  CHECK(pool.parts(pool.disjunction({p, ~q})) == std::vector<Formula>{p, ~q});
  CHECK(pool.parts(p).empty());
  CHECK(pool.conjuncts(pool.conjunction({p, ~q})) == std::vector<Formula>{p, ~q});
  CHECK(pool.conjuncts(pool.disjunction({p, ~q})) == std::vector<Formula>{pool.disjunction({p, ~q})});
}

TEST_CASE("the literals that prove a formula") {
  FormulaPool pool(5);
  const Literal p(0, true), q(1, true), r(2, true), s(3, true), t(4, true);
  LiteralSet known(5);
  for (Literal l : {p, ~q, r}) known.insert(l);
  const auto proof = [&](Formula f) -> std::optional<std::vector<Literal>> {
    LiteralSet result(5);
    if (pool.prove(f, known, result)) return result.literals();
    CHECK(result.literals().empty());
    return std::nullopt;
  };
  using Literals = std::vector<Literal>;
  CHECK(proof(Formula(true)) == Literals{});
  CHECK(proof(p) == Literals{p});
  CHECK(proof(pool.conjunction({p, ~q})) == Literals{p, ~q});
  CHECK(proof(pool.disjunction({s, r})) == Literals{r});
  CHECK(proof(pool.disjunction({r, p, ~q})) == Literals{p});  // the first one is enough
  CHECK(proof(pool.disjunction({q, pool.conjunction({p, pool.disjunction({q, r})})})) == Literals{p, r});
  CHECK(proof(pool.disjunction({pool.conjunction({p, s}), pool.conjunction({r, ~q})})) == Literals{~q, r});
  for (Formula f : {Formula(false), Formula(q), Formula(s), pool.conjunction({p, s}), pool.disjunction({q, t})}) {
    CHECK(proof(f) == std::nullopt);
  }
  CHECK(proof(pool.disjunction({s, ~s})) == Literals{});  // the pool makes it the constant true
}

TEST_CASE("a proof takes time in proportion to the formula") {
  // Every disjunction has the rest of the formula as its second part.
  constexpr int kDepth = 20000;
  FormulaPool pool(2);
  const Literal no(0, true), yes(1, true);
  Formula f = yes;
  for (int i = 0; i < kDepth; ++i) f = pool.disjunction({no, pool.conjunction({yes, f})});
  LiteralSet known(2), proof(2);
  known.insert(~no);
  known.insert(yes);
  CHECK(pool.prove(f, known, proof));
  CHECK(proof.literals() == std::vector<Literal>{yes});

  // Here both parts of every conjunction have the rest of the formula: unfolded, it has more than a million parts.
  FormulaPool shared(3);
  const Literal p(0, true), q(1, true), r(2, true);
  LiteralSet only_p(3), proof_of_p(3);
  for (Literal l : {p, ~q, ~r}) only_p.insert(l);
  f = p;
  for (int i = 0; i < 20; ++i) f = shared.conjunction({shared.disjunction({q, f}), shared.disjunction({r, f})});
  CHECK(longest_work([&](Deadline&) { CHECK(shared.prove(f, only_p, proof_of_p)); }) < 100000);
  CHECK(proof_of_p.literals() == std::vector<Literal>{p});
}

TEST_CASE("three-valued evaluation") {
  FormulaPool pool(3);
  const LiteralSet known = set_of({p, ~q});  // r is unknown
  CHECK(value(pool, Formula(true), known) == true);
  CHECK(value(pool, p, known) == true);
  CHECK(value(pool, q, known) == false);
  CHECK(value(pool, ~q, known) == true);
  CHECK(value(pool, ~r, known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({p, r}), known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({q, r}), known) == false);
  CHECK(value(pool, pool.disjunction({p, r}), known) == true);
  CHECK(value(pool, pool.disjunction({q, r}), known) == std::nullopt);
  CHECK(value(pool, pool.conjunction({r, pool.disjunction({q, ~p})}), known) == false);
  const auto equivalence = [&](Literal a, Literal b) {
    return pool.conjunction({pool.disjunction({~a, b}), pool.disjunction({a, ~b})});
  };
  CHECK(value(pool, equivalence(p, q), known) == false);
  CHECK(value(pool, equivalence(p, r), known) == std::nullopt);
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

TEST_CASE("a formula of another pool can be substituted into") {
  FormulaPool from(3), pool(4);
  from.conjunction({p, r});
  const Formula f = from.disjunction({from.conjunction({p, q}), ~r});
  FormulaPool::Memo memo;
  const auto next = [](int fact) { return Literal(fact + 1, true); };
  CHECK(pool.substitute(from, f, next, memo) == pool.disjunction({pool.conjunction({q, r}), Literal(3, false)}));
}

TEST_CASE("a formula that a pool does not have is an error") {
  FormulaPool pool(3);
  const FormulaPool empty(3);
  CHECK_THROWS_AS(empty.parts(pool.conjunction({p, q})), std::out_of_range);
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
  const auto expect_error = [&](const std::vector<int>& tokens, const char* message) {
    CHECK_THROWS_WITH_AS(pool.from_postfix(tokens), message, std::invalid_argument);
  };
  expect_error({}, "the tokens are not one formula");
  expect_error({P, Q}, "the tokens are not one formula");
  for (int token : {AND(2), FormulaPool::kNot}) expect_error({token}, "an operator of a formula lacks an operand");
  expect_error({P, AND(2)}, "an operator of a formula lacks an operand");
  expect_error({6}, "a formula names a fact that does not exist");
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

  const Formula f = pool.disjunction({both, pool.conjunction({~both, r})});
  CHECK(pool.to_postfix(f).size() == 3 + 3 + 1);
  CHECK(pool.from_postfix(pool.to_postfix(f)) == f);
  Rng rng(1);
  for (int i = 0; i < 200; ++i) {
    const Formula random = random_formula(pool, 4, rng);
    CHECK(pool.from_postfix(pool.to_postfix(random)) == random);
  }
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

TEST_CASE("dropping the formulas that are not used") {
  FormulaPool pool(3);
  const Formula fixed = pool.conjunction({p, q});
  const std::size_t size = pool.size();
  const Formula unused = pool.conjunction({p, r});
  const Formula inner = pool.conjunction({~p, r});
  const Formula f = pool.disjunction({fixed, inner});
  pool.disjunction({unused, inner});
  std::vector<Formula> some{f, ~inner, Formula(q)}, others{Formula(true), ~f};
  pool.keep_only(size, {&some, &others});
  CHECK(pool.size() == size + 2);
  CHECK(some ==
        std::vector<Formula>{pool.disjunction({fixed, pool.conjunction({~p, r})}), pool.disjunction({p, ~r}), q});
  CHECK(others == std::vector<Formula>{Formula(true), ~some[0]});
  CHECK(pool.size() == size + 2);  // nothing had to be built again
  pool.keep_only(size, {});
  CHECK(pool.size() == size);
  CHECK(pool.conjunction({p, q}) == fixed);
  pool.keep_only(FormulaPool(3).size(), {});
  CHECK(pool.size() == FormulaPool(3).size());
}

TEST_CASE("a formula with many parts can be one part of others") {
  constexpr int kFacts = 40;
  FormulaPool pool(kFacts);
  std::vector<Formula> literals;
  for (int fact = 1; fact < kFacts; ++fact) literals.emplace_back(Literal(fact, true));
  const Formula all = pool.conjunction(literals);
  const Formula one = pool.as_one_part(all);
  CHECK(pool.kind(one) == Kind::Conjunction);
  CHECK(pool.kind(~one) == Kind::Disjunction);
  CHECK(pool.parts(one) == literals);
  CHECK(pool.conjuncts(one) == literals);
  CHECK(pool.as_one_part(~all) == ~one);
  CHECK(pool.as_one_part(one) == one);

  CHECK(pool.conjunction({one, Formula(true)}) == one);
  CHECK(pool.conjunction({one, ~one}) == Formula(false));
  const Formula f = pool.conjunction({p, one});
  CHECK(pool.parts(f) == std::vector<Formula>{p, one});
  CHECK(pool.parts(pool.disjunction({p, ~one})) == std::vector<Formula>{p, ~one});

  // It stays one part after a substitution as long as it has many parts.
  LiteralSet known(kFacts);
  known.insert(q);
  literals.erase(literals.begin());
  CHECK(pool.simplify(f, known) == pool.conjunction({p, pool.as_one_part(pool.conjunction(literals))}));
  for (int fact = 1; fact < kFacts - 2; ++fact) known.insert({fact, true});
  CHECK(pool.simplify(f, known) == pool.conjunction({p, Literal(kFacts - 2, true), Literal(kFacts - 1, true)}));

  const Formula pair = pool.conjunction({p, q});
  CHECK(pool.as_one_part(pair) == pair);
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
