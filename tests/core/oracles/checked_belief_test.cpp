// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/checked_belief.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <stdexcept>

#include "oracles/explicit_belief.hpp"
#include "util/errors.hpp"

using namespace cpor;

namespace {

const Literal p(0, true), q(1, true), r(2, true);

/// One of p and q is true, r is false. The action "copy" sets r to the value of p and clears p.
struct Example {
  Example() {
    problem->initial.known.insert(~r);
    problem->initial.oneofs.push_back({p, q});
    problem->add_action("copy", Formula(true), {{p, r}, {~p, ~r}, {Formula(true), ~p}});
    p_or_q = problem->formulas.disjunction({p, q});
    p_or_r = problem->formulas.disjunction({p, r});
    q_and_not_r = problem->formulas.conjunction({q, ~r});
    not_r_and_p_or_q = problem->formulas.conjunction({~r, p_or_q});
  }

  /// The check of a belief of type Tested.
  template <class Tested = ExplicitBelief>
  CheckedBelief check() const {
    const auto run = std::make_shared<Run>();
    return {problem, std::make_shared<Tested>(problem, 8, run), std::make_shared<ExplicitBelief>(problem, 8, run)};
  }

  std::shared_ptr<Problem> problem = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "r"});
  Formula p_or_q{true}, p_or_r{true}, q_and_not_r{true}, not_r_and_p_or_q{true};
};

struct Contradictory : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  bool consistent() const override { return false; }
};

struct Credulous : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  bool entails(Formula, const std::vector<Literal>&) const override { return true; }
};

struct Overconfident : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  LiteralSet known() const override {
    LiteralSet known = ExplicitBelief::known();
    known.insert(q);
    return known;
  }
};

struct Forgetful : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  LiteralSet known() const override { return LiteralSet(3); }
};

struct Inattentive : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  Ptr apply(int) const override { return std::make_shared<Inattentive>(*this); }
  Ptr observe(Literal) const override { return std::make_shared<Inattentive>(*this); }
};

struct FirstWorld : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  std::optional<World> world(const std::vector<Literal>&, const std::vector<State>&) const override {
    return worlds().front();
  }
  std::optional<World> witness(Formula) const override { return worlds().front(); }
};

struct NoWorld : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  std::optional<World> world(const std::vector<Literal>&, const std::vector<State>&) const override { return {}; }
  std::optional<World> witness(Formula) const override { return {}; }
};

struct Late : ExplicitBelief {
  using ExplicitBelief::ExplicitBelief;
  bool entails(Formula, const std::vector<Literal>&) const override { throw Interrupted("late"); }
};

}  // namespace

TEST_CASE("right answers of a belief pass") {
  const Example example;
  const CheckedBelief start = example.check();
  CHECK(start.consistent());
  CHECK(start.entails(~r));
  CHECK(start.entails(example.q_and_not_r, {~p}));
  CHECK(start.known().contains(~r));
  State only_p(3), only_r(3);
  only_p.assign(p);
  only_r.assign(r);
  CHECK(start.world({p}) == World{only_p, only_p});
  const auto now = start.apply(0)->observe(r);
  CHECK(now->entails(~p));
  CHECK(now->known().contains(r));
  const World world{only_p, only_r};
  CHECK(now->world({q}) == world);
  CHECK_FALSE(now->world({}, {only_p}));
  CHECK(now->witness(q) == world);
  CHECK_FALSE(now->witness(r));
}

TEST_CASE("wrong yes-or-no answers of a belief are caught") {
  const Example example;
  CHECK_THROWS_WITH_AS(example.check<Contradictory>().consistent(),
                       "consistent() is false, but should be true; history: none", std::logic_error);
  CHECK_THROWS_WITH_AS(example.check<Credulous>().entails(example.p_or_r, {~r, q}),
                       "entails((p or r), [not r, q]) is true, but should be false; history: none", std::logic_error);
  CHECK_THROWS_WITH_AS(example.check<Inattentive>().apply(0)->observe(~r)->entails(example.q_and_not_r),
                       "entails((q and not r), []) is false, but should be true; history: (copy) (observe not r)",
                       std::logic_error);
}

TEST_CASE("a literal that is wrongly known is caught") {
  CHECK_THROWS_WITH_AS(Example().check<Overconfident>().known(),
                       "known() contains q, which is not entailed; history: none", std::logic_error);
}

TEST_CASE("known literals may be missing until a query without assumptions has proved them") {
  const Example example;
  const CheckedBelief belief = example.check<Forgetful>();
  belief.entails(q, {~p});
  belief.entails(q);
  belief.entails(example.p_or_q);
  CHECK_FALSE(belief.known().contains(~r));
  belief.entails(~r);
  CHECK_THROWS_WITH_AS(belief.known(), "known() lacks not r, which entails() has proved; history: none",
                       std::logic_error);

  const CheckedBelief of_conjunction = example.check<Forgetful>();
  of_conjunction.entails(example.not_r_and_p_or_q);
  CHECK_THROWS_AS(of_conjunction.known(), std::logic_error);
}

TEST_CASE("a world other than the determined one is caught") {
  const Example example;
  const auto worlds = ExplicitBelief(example.problem, 8, std::make_shared<Run>()).worlds();
  const State only_q = worlds.front().initial, only_p = worlds.back().initial;
  CHECK_THROWS_WITH_AS(example.check<FirstWorld>().world({~r, p}),
                       "world([not r, p]) is [q], now [q], but should be [p], now [p]; history: none",
                       std::logic_error);
  CHECK_THROWS_WITH_AS(example.check<FirstWorld>().witness(q),
                       "witness(q) is [q], now [q], but should be [p], now [p]; history: none", std::logic_error);
  CHECK_THROWS_WITH_AS(example.check<FirstWorld>().world({}, {only_p, only_q}),
                       "world([], not [p], not [q]) is [q], now [q], but should be none; history: none",
                       std::logic_error);
  CHECK_THROWS_AS(example.check<FirstWorld>().witness(~r), std::logic_error);
  CHECK_THROWS_WITH_AS(example.check<NoWorld>().world({}, {only_p}),
                       "world([], not [p]) is none, but should be [q], now [q]; history: none", std::logic_error);
  CHECK_THROWS_AS(example.check<NoWorld>().witness(q), std::logic_error);

  const auto copied = example.check<Inattentive>().apply(0);
  CHECK_THROWS_WITH_AS(copied->world({p}), "world([p]) is [p], now [p], but should be [p], now [r]; history: (copy)",
                       std::logic_error);
  CHECK_THROWS_AS(copied->witness(q), std::logic_error);
}

TEST_CASE("an exception of the belief passes through its check") {
  CHECK_THROWS_AS(Example().check<Late>().entails(r), Interrupted);
}
