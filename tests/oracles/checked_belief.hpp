// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "belief/belief.hpp"

namespace cpor {

/// Gives the answers of a belief and throws std::logic_error, with the history that led there, if one differs from
/// the answer of an oracle for the same problem. An exception of the belief passes through.
class CheckedBelief : public Belief {
 public:
  /// `belief` and `oracle` stand for the same history of the problem.
  CheckedBelief(std::shared_ptr<const Problem> problem, Ptr belief, Ptr oracle);

  bool consistent() const override;
  bool entails(Formula f, const std::vector<Literal>& assuming = {}) const override;
  /// The literals are checked one by one, and those that entails() proved must be among them.
  LiteralSet known() const override;
  Ptr apply(int action) const override;
  Ptr observe(Literal literal) const override;
  std::optional<World> world(const std::vector<Literal>& preferences,
                             const std::vector<State>& excluding = {}) const override;
  std::optional<World> witness(Formula f) const override;

 private:
  /// The checked belief after one more step.
  Ptr next(const std::string& step, Ptr belief, Ptr oracle) const;
  template <class Answer>
  void compare(const Answer& answer, const Answer& expected, const std::function<std::string()>& query) const;
  [[noreturn]] void fail(const std::string& contradiction) const;

  std::shared_ptr<const Problem> problem_;
  Ptr belief_;
  Ptr oracle_;
  std::string history_;
  mutable LiteralSet proved_;  // by entails() without assumptions
};

}  // namespace cpor
