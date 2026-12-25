// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

#include "logic/literal.hpp"
#include "util/bitset.hpp"

namespace cpor {

/// A complete assignment of truth values to facts.
class State {
 public:
  explicit State(int facts = 0) : true_facts_(facts) {}

  int facts() const { return static_cast<int>(true_facts_.size()); }
  bool operator[](int fact) const { return true_facts_.test(fact); }
  bool satisfies(Literal l) const { return (*this)[l.fact()] == l.value(); }
  void assign(Literal l) { true_facts_.set(l.fact(), l.value()); }

  std::size_t hash() const { return true_facts_.hash(); }
  friend bool operator==(const State& a, const State& b) { return a.true_facts_ == b.true_facts_; }
  friend bool operator!=(const State& a, const State& b) { return !(a == b); }
  friend bool operator<(const State& a, const State& b) { return a.true_facts_ < b.true_facts_; }

 private:
  BitSet true_facts_;
};

/// A possible initial state together with the state it has become through a history of actions.
struct World {
  State initial;
  State current;

  friend bool operator==(const World& a, const World& b) { return a.initial == b.initial && a.current == b.current; }
};

}  // namespace cpor
