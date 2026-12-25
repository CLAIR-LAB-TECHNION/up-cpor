// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

#include "util/errors.hpp"

namespace cpor {

/// The time limit of one call into the planner. Long computations call check() regularly.
class Deadline {
 public:
  using Clock = std::chrono::steady_clock;

  /// check() calls `poll` when `interval` has passed since the last call; it may throw to stop the computation.
  explicit Deadline(std::function<void()> poll = {}, Clock::duration interval = std::chrono::milliseconds(50))
      : poll_(std::move(poll)), interval_(interval) {}

  /// Starts the clock; no value means no limit.
  void start(std::optional<double> seconds) {
    start_ = Clock::now();
    limit_ = seconds;
  }

  double elapsed() const { return std::chrono::duration<double>(Clock::now() - start_).count(); }

  /// Seconds left, infinite without a limit, never negative.
  double remaining() const {
    if (!limit_) return std::numeric_limits<double>::infinity();
    const double left = *limit_ - elapsed();
    return left > 0 ? left : 0;
  }

  /// Throws Interrupted once the limit has passed.
  void check() {
    if (limit_ && elapsed() >= *limit_) throw Interrupted("the time limit was reached");
    if (poll_ && Clock::now() >= next_poll_) {
      next_poll_ = Clock::now() + interval_;
      poll_();
    }
  }

 private:
  std::function<void()> poll_;
  Clock::duration interval_;
  Clock::time_point start_ = Clock::now();
  Clock::time_point next_poll_ = start_;
  std::optional<double> limit_;
};

}  // namespace cpor
