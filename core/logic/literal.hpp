// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

#include "util/bitset.hpp"

namespace cpor {

/// A fact or its negation. The two literals of a fact have consecutive codes, the positive one first.
class Literal {
 public:
  constexpr Literal(int fact, bool value) : code_(2 * fact + (value ? 0 : 1)) {}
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

/// A set of literals over a fixed number of facts.
class LiteralSet {
 public:
  explicit LiteralSet(int facts = 0) : codes_(2 * static_cast<std::size_t>(facts)) {}

  int facts() const { return static_cast<int>(codes_.size() / 2); }
  bool contains(Literal l) const { return codes_.test(l.code()); }
  void insert(Literal l) { codes_.set(l.code(), true); }
  void erase(Literal l) { codes_.set(l.code(), false); }
  bool is_subset_of(const LiteralSet& other) const { return codes_.is_subset_of(other.codes_); }

  friend bool operator==(const LiteralSet& a, const LiteralSet& b) { return a.codes_ == b.codes_; }
  friend bool operator!=(const LiteralSet& a, const LiteralSet& b) { return !(a == b); }

 private:
  BitSet codes_;
};

}  // namespace cpor
