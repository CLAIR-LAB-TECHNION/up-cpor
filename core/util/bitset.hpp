// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cpor {

/// A fixed-size set of small integers.
class BitSet {
 public:
  explicit BitSet(std::size_t size = 0) : size_(size), words_((size + 63) / 64) {}

  std::size_t size() const { return size_; }

  bool test(std::size_t i) const { return (words_[i / 64] >> (i % 64)) & 1; }

  void set(std::size_t i, bool value) {
    const std::uint64_t bit = std::uint64_t{1} << (i % 64);
    words_[i / 64] = value ? words_[i / 64] | bit : words_[i / 64] & ~bit;
  }

  bool is_subset_of(const BitSet& other) const {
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

  friend bool operator==(const BitSet& a, const BitSet& b) { return a.words_ == b.words_; }
  friend bool operator!=(const BitSet& a, const BitSet& b) { return !(a == b); }
  friend bool operator<(const BitSet& a, const BitSet& b) { return a.words_ < b.words_; }

 private:
  std::size_t size_;
  std::vector<std::uint64_t> words_;
};

}  // namespace cpor
