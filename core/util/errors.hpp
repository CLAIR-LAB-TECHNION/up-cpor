// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdexcept>

namespace cpor {

/// The deadline passed or the caller asked to stop. Never an answer to the question that was being computed.
struct Interrupted : std::runtime_error {
  using std::runtime_error::runtime_error;
};

/// The problem uses a feature that the planner does not handle.
struct UnsupportedProblem : std::runtime_error {
  using std::runtime_error::runtime_error;
};

/// An observation that no state of the belief can produce.
struct InconsistentObservation : std::runtime_error {
  using std::runtime_error::runtime_error;
};

}  // namespace cpor
