// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "util/bitset.hpp"
#include "util/narrow.hpp"

namespace cpor {

/// A fact or its negation. The two literals of a fact have consecutive codes, the positive one first.
class Literal {
 public:
  /// Throws std::length_error if the code does not fit into an int.
  constexpr Literal(int fact, bool value) : code_(narrow<int>(2 * static_cast<std::size_t>(fact) + (value ? 0 : 1))) {}
  static constexpr Literal from_code(int code) { return Literal(code / 2, code % 2 == 0); }

  constexpr int fact() const { return code_ / 2; }
  constexpr bool value() const { return code_ % 2 == 0; }
  constexpr int code() const { return code_; }

  constexpr Literal operator~() const { return Literal(fact(), !value()); }
  friend constexpr bool operator==(Literal a, Literal b) { return a.code_ == b.code_; }
  friend constexpr bool operator!=(Literal a, Literal b) { return a.code_ != b.code_; }
  friend constexpr bool operator<(Literal a, Literal b) { return a.code_ < b.code_; }

 private:
  int code_;
};

/// A set of literals over a fixed number of facts. It has both literals of a fact where they contradict each other, as
/// the known literals of a belief without a possible state can.
class LiteralSet {
 public:
  explicit LiteralSet(int facts = 0) : codes_(narrow<int>(2 * static_cast<std::size_t>(facts))) {}

  int facts() const { return static_cast<int>(codes_.size() / 2); }
  bool contains(Literal l) const { return codes_.test(l.code()); }
  /// The value of a fact, if one of its literals is in the set.
  std::optional<bool> value(int fact) const {
    if (contains({fact, true})) return true;
    if (contains({fact, false})) return false;
    return std::nullopt;
  }
  void insert(Literal l) { codes_.set(l.code(), true); }
  void erase(Literal l) { codes_.set(l.code(), false); }
  /// The members in ascending order.
  std::vector<Literal> literals() const {
    std::vector<Literal> result;
    for (int code = 0; code < 2 * facts(); ++code) {
      if (codes_.test(code)) result.push_back(Literal::from_code(code));
    }
    return result;
  }
  bool is_subset_of(const LiteralSet& other) const { return codes_.is_subset_of(other.codes_); }

  friend bool operator==(const LiteralSet& a, const LiteralSet& b) { return a.codes_ == b.codes_; }
  friend bool operator!=(const LiteralSet& a, const LiteralSet& b) { return !(a == b); }

 private:
  BitSet codes_;
};

}  // namespace cpor
