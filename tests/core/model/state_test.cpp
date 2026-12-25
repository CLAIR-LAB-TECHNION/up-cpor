// SPDX-License-Identifier: GPL-3.0-or-later
#include "model/state.hpp"

#include <doctest/doctest.h>

using namespace cpor;

TEST_CASE("worlds are equal if both of their states are") {
  const State a(1);
  State b(1);
  b.assign({0, true});
  CHECK(World{a, b} == World{a, b});
  CHECK_FALSE(World{a, b} == World{a, a});
  CHECK_FALSE(World{a, b} == World{b, b});
}
