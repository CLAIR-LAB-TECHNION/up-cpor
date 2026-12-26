// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <utility>

#include "util/deadline.hpp"
#include "util/metrics.hpp"
#include "util/rng.hpp"
#include "util/trace.hpp"

namespace cpor {

/// What the components of one solve, or of one online session, share.
struct Run {
  explicit Run(std::uint64_t seed = 0, Trace trace_to = {}, Deadline limit = Deadline())
      : rng(seed), trace(std::move(trace_to)), deadline(std::move(limit)) {}

  Rng rng;
  Trace trace;
  Deadline deadline;
  Metrics metrics;
  bool in_use = false;  // by a call from Python, see its binding
};

}  // namespace cpor
