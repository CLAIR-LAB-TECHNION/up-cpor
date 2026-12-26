// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace cpor {

/// The number in 32 bits. Throws std::length_error if it does not fit.
inline std::uint32_t narrow(std::size_t number) {
  if (number > std::numeric_limits<std::uint32_t>::max())
    throw std::length_error("the problem needs too many formulas");
  return static_cast<std::uint32_t>(number);
}

}  // namespace cpor
