// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>

namespace cpor {

/// Counters and timers of one solve, by name.
struct Metrics {
  std::map<std::string, std::int64_t> counts;
  std::map<std::string, double> seconds;
};

/// Adds the time until it is destroyed to one timer and one call to the counter of the same name.
class ScopedTimer {
 public:
  ScopedTimer(Metrics& metrics, const std::string& name) : seconds_(metrics.seconds[name]) { ++metrics.counts[name]; }
  ScopedTimer(const ScopedTimer&) = delete;
  ScopedTimer& operator=(const ScopedTimer&) = delete;
  ~ScopedTimer() { seconds_ += std::chrono::duration<double>(Clock::now() - start_).count(); }

 private:
  using Clock = std::chrono::steady_clock;
  double& seconds_;
  Clock::time_point start_ = Clock::now();
};

}  // namespace cpor
