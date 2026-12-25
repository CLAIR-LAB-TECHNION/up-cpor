// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace cpor {

/// How much a trace shows; each level includes the ones before it.
enum class TraceLevel { Off = 0, Plans = 1, Branches = 2, Queries = 3 };

/// One step of a decision trace: a name and named values.
struct TraceEvent {
  using Value = std::variant<std::int64_t, double, std::string, std::vector<std::int64_t>>;

  TraceLevel level;
  std::string name;
  std::vector<std::pair<std::string, Value>> values;
};

/// Sends the events up to a level to a sink.
class Trace {
 public:
  using Sink = std::function<void(const TraceEvent&)>;

  Trace() = default;
  Trace(TraceLevel level, Sink sink) : level_(sink ? level : TraceLevel::Off), sink_(std::move(sink)) {}

  /// Ask before collecting the values of an event.
  bool shows(TraceLevel level) const { return level <= level_; }

  void emit(TraceLevel level, std::string name, std::vector<std::pair<std::string, TraceEvent::Value>> values) const {
    if (shows(level)) sink_({level, std::move(name), std::move(values)});
  }

 private:
  TraceLevel level_ = TraceLevel::Off;
  Sink sink_;
};

}  // namespace cpor
