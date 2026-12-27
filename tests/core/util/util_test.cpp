// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "util/bitset.hpp"
#include "util/deadline.hpp"
#include "util/metrics.hpp"
#include "util/narrow.hpp"
#include "util/rng.hpp"
#include "util/run.hpp"
#include "util/trace.hpp"

using namespace cpor;

TEST_CASE("numbers that do not fit are an error") {
  CHECK(narrow<std::uint32_t>(UINT32_MAX) == UINT32_MAX);
  CHECK_THROWS_AS(narrow<std::uint32_t>(std::size_t{UINT32_MAX} + 1), std::length_error);
  CHECK(narrow<int>(INT_MAX) == INT_MAX);
  CHECK_THROWS_AS(narrow<int>(std::size_t{INT_MAX} + 1), std::length_error);
  CHECK((narrow<int, 27>((1 << 27) - 1)) == (1 << 27) - 1);
  CHECK_THROWS_AS((narrow<int, 27>(1 << 27)), std::length_error);
}

TEST_CASE("bit sets") {
  BitSet a(100), b(100);
  a.set(3, true);
  a.set(70, true);
  CHECK(a.test(70));
  CHECK_FALSE(a.test(71));
  CHECK(a != b);
  CHECK(b.is_subset_of(a));
  b.set(3, true);
  CHECK_FALSE(a.is_subset_of(b));
  a.set(3, false);
  CHECK_FALSE(a.is_subset_of(b));  // b has more of the small numbers, but not 70
  a.set(3, true);
  b.set(70, true);
  CHECK(a == b);
  a.set(3, false);
  CHECK_FALSE(a.test(3));
}

TEST_CASE("bit sets check their sizes") {
  BitSet set(3);
  CHECK_THROWS_AS(set.test(3), std::out_of_range);
  CHECK_THROWS_AS(set.set(3, true), std::out_of_range);
  CHECK(set != BitSet(4));
  CHECK(set < BitSet(4));
  CHECK_THROWS_AS(set.is_subset_of(BitSet(0)), std::invalid_argument);
}

TEST_CASE("the generator gives the reference numbers of SplitMix64") {
  Rng rng(1234567);
  CHECK(rng.next() == 6457827717110365317u);
  CHECK(rng.next() == 3203168211198807973u);
  CHECK(rng.next() == 9817491932198370423u);
  CHECK(Run(UINT64_MAX).rng.next() == Rng(UINT64_MAX).next());
}

TEST_CASE("bounded numbers and shuffling") {
  Rng rng(0);
  std::vector<int> seen(3);
  for (int i = 0; i < 300; ++i) ++seen.at(rng.below(3));
  CHECK(*std::min_element(seen.begin(), seen.end()) > 60);
  // With the bound 2^64 - n, results below n would come up twice as often if numbers below n were not skipped.
  const std::uint64_t first = Rng(1234567).next();
  CHECK(Rng(1234567).below(-first) == first);
  CHECK(Rng(1234567).below(-(first + 1)) == 9817491932198370423u);  // the third number, as the second is even lower
  std::vector<int> items{1, 2, 3, 4, 5};
  rng.shuffle(items);
  std::sort(items.begin(), items.end());
  CHECK(items == std::vector<int>{1, 2, 3, 4, 5});
  std::map<std::string, int> orders;
  for (int i = 0; i < 600; ++i) {
    std::vector<char> letters{'a', 'b', 'c'};
    rng.shuffle(letters);
    ++orders[std::string(letters.begin(), letters.end())];
  }
  CHECK(orders.size() == 6);
  for (const auto& entry : orders) CHECK_MESSAGE((entry.second > 70 && entry.second < 130), entry.first);
}

TEST_CASE("a deadline interrupts once it has passed") {
  Deadline deadline;
  deadline.check();
  CHECK(deadline.remaining() > 1e9);
  deadline.start(1000.0);
  deadline.check();
  CHECK(deadline.remaining() <= 1000.0);
  deadline.start(1.0);
  const double left = deadline.remaining();
  CHECK(left >= 1.0 - deadline.elapsed());
  deadline.start(0.001);
  const auto check_until_the_end = [&] {
    while (deadline.elapsed() < 10) deadline.check();
  };
  CHECK_THROWS_AS(check_until_the_end(), Interrupted);

  const auto before = Deadline::Clock::now();
  deadline.start(0.0);  // the time of the earlier calls does not count
  const double elapsed = deadline.elapsed();
  CHECK(elapsed <= std::chrono::duration<double>(Deadline::Clock::now() - before).count());
  CHECK(deadline.remaining() == 0.0);
  CHECK_THROWS_AS(deadline.check(), Interrupted);
  deadline.start(std::nullopt);
  deadline.check();
}

TEST_CASE("a deadline lets its owner stop the computation, but does not ask it at every check") {
  for (const std::optional<double> limit : {std::optional<double>(), std::optional(1000.0)}) {
    int polls = 0;
    Deadline deadline([&] { throw ++polls; }, std::chrono::hours(1));
    deadline.start(limit);
    CHECK_THROWS_AS(deadline.check(), int);
    deadline.check();
    CHECK(polls == 1);
    deadline.start(0.0);
    CHECK_THROWS_AS(deadline.check(), Interrupted);
  }
}

TEST_CASE("a trace shows the events up to its level") {
  std::vector<std::string> names;
  const Trace trace(TraceLevel::Branches, [&](const TraceEvent& event) { names.push_back(event.name); });
  trace.emit(TraceLevel::Plans, "plan", {{"length", std::int64_t{3}}});
  trace.emit(TraceLevel::Queries, "query", {});
  trace.emit(TraceLevel::Branches, "branch", {});
  CHECK(names == std::vector<std::string>{"plan", "branch"});
  CHECK_FALSE(Trace().shows(TraceLevel::Plans));
  CHECK_FALSE(Trace(TraceLevel::Queries, nullptr).shows(TraceLevel::Plans));
}

TEST_CASE("a timer adds its time and counts its uses") {
  using Clock = std::chrono::steady_clock;
  const auto seconds_since = [](Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
  };
  Metrics metrics;
  const Clock::time_point before = Clock::now();
  for (int i = 0; i < 2; ++i) {
    const ScopedTimer timer(metrics, "sat");
    const Clock::time_point start = Clock::now();
    while (seconds_since(start) < 0.001) {
    }
  }
  CHECK(metrics.counts.at("sat") == 2);
  CHECK(metrics.seconds.at("sat") >= 0.002);
  CHECK(metrics.seconds.at("sat") <= seconds_since(before));
}
