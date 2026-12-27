// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/literal.hpp"

#include <doctest/doctest.h>

#include <stdexcept>

using namespace cpor;

TEST_CASE("a literal's codes and negation") {
  const Literal p(0, true), q(1, true);
  CHECK(Literal::from_code(p.code()) == p);
  CHECK(Literal::from_code((~q).code()) == ~q);
  CHECK((~q).fact() == 1);
  CHECK_FALSE((~q).value());
  CHECK(~~q == q);
}

TEST_CASE("a literal whose code does not fit into an int is an error") {
  constexpr int kLast = (1 << 30) - 1;
  CHECK(Literal(kLast, false).fact() == kLast);
  CHECK_THROWS_AS(Literal(kLast + 1, true), std::length_error);
}

TEST_CASE("a set of literals gives values to some facts") {
  const Literal a(5, true), not_b(12, false), c(70, true);
  LiteralSet known(100);
  CHECK(known.literals().empty());
  for (Literal l : {c, a, not_b}) known.insert(l);
  CHECK(known.value(5) == true);
  CHECK(known.value(12) == false);
  CHECK(known.value(70) == true);
  CHECK(known.value(99) == std::nullopt);
  CHECK(known.literals() == std::vector<Literal>{a, not_b, c});

  LiteralSet less = known;
  CHECK(less == known);
  less.erase(a);
  CHECK(less.value(5) == std::nullopt);
  CHECK(less != known);
  CHECK(less.is_subset_of(known));
  CHECK_FALSE(known.is_subset_of(less));

  known.insert(~a);  // a contradiction
  CHECK(known.contains(a));
  CHECK(known.value(5).has_value());
  known.erase(a);
  CHECK(known.value(5) == false);
}
