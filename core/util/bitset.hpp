// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace cpor {

/// A fixed-size set of small integers. A number beyond the size throws std::out_of_range.
class BitSet {
 public:
  explicit BitSet(std::size_t size = 0) : size_(size), words_((size + 63) / 64) {}

  std::size_t size() const { return size_; }

  bool test(std::size_t i) const {
    check(i);
    return (words_[i / 64] >> (i % 64)) & 1;
  }

  void set(std::size_t i, bool value) {
    check(i);
    const std::uint64_t bit = std::uint64_t{1} << (i % 64);
    words_[i / 64] = value ? words_[i / 64] | bit : words_[i / 64] & ~bit;
  }

  /// Throws std::invalid_argument if the sizes differ.
  bool is_subset_of(const BitSet& other) const {
    if (size_ != other.size_) throw std::invalid_argument("sets of different sizes");
    for (std::size_t w = 0; w < words_.size(); ++w) {
      if (words_[w] & ~other.words_[w]) return false;
    }
    return true;
  }

  std::size_t hash() const {
    std::uint64_t h = 0;
    for (std::uint64_t word : words_) h = (h ^ word) * 0x9E3779B97F4A7C15u, h ^= h >> 32;
    return static_cast<std::size_t>(h);
  }

  friend bool operator==(const BitSet& a, const BitSet& b) { return a.size_ == b.size_ && a.words_ == b.words_; }
  friend bool operator!=(const BitSet& a, const BitSet& b) { return !(a == b); }
  friend bool operator<(const BitSet& a, const BitSet& b) {
    return std::tie(a.size_, a.words_) < std::tie(b.size_, b.words_);
  }

 private:
  void check(std::size_t i) const {
    if (i >= size_) throw std::out_of_range("a number beyond the size of a set");
  }

  std::size_t size_;
  std::vector<std::uint64_t> words_;
};

}  // namespace cpor
