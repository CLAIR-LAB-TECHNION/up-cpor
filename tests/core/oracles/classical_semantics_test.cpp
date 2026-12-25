// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/classical_semantics.hpp"

#include <doctest/doctest.h>

using namespace cpor;

namespace {

State state_of(std::vector<int> true_facts) { return initial_state({3, std::move(true_facts), {}, {}}); }

}  // namespace

TEST_CASE("a condition is a conjunction of facts") {
  CHECK(all_true({}, state_of({})));
  CHECK(all_true({0, 2}, state_of({0, 2})));
  CHECK_FALSE(all_true({0, 1}, state_of({0, 2})));
}

TEST_CASE("the conditions of an operator read the state before it") {
  const ClassicalTask::Operator swap{{}, {{{0}, {1}, {0}}, {{1}, {0}, {1}}}};
  CHECK(progress(swap, state_of({0})) == state_of({1}));
  CHECK(progress(swap, state_of({1})) == state_of({0}));

  const ClassicalTask::Operator clear_both{{}, {{{0}, {}, {0}}, {{0}, {}, {1}}}};
  CHECK(progress(clear_both, state_of({0, 1})) == state_of({}));
}

TEST_CASE("an operator adds after it deletes") {
  const ClassicalTask::Operator within_an_effect{{}, {{{}, {0}, {0, 1}}}};
  const ClassicalTask::Operator across_effects{{}, {{{}, {0}, {}}, {{}, {}, {0, 1}}}};
  for (const auto& op : {within_an_effect, across_effects}) CHECK(progress(op, state_of({1, 2})) == state_of({0, 2}));
}
