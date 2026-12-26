// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>

namespace cpor {

[[noreturn]] inline void does_not_fit(int bits) {
  throw std::length_error("a number that the problem needs does not fit into " + std::to_string(bits) + " bits");
}

/// The number in a smaller type. Throws std::length_error if it needs more than `bits` bits.
template <class To, int bits = std::numeric_limits<To>::digits>
constexpr To narrow(std::size_t number) {
  if (number >> bits != 0) does_not_fit(bits);
  return static_cast<To>(number);
}

}  // namespace cpor
