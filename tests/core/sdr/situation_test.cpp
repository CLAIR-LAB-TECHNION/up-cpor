// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/situation.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <stdexcept>

#include "oracles/explicit_belief.hpp"
#include "util/run.hpp"

using namespace cpor;

namespace {

const Literal p(0, true), q(1, true), done(2, true);

/// p and q are hidden; "a" makes done true where q holds, q where p holds, and deletes p.
std::shared_ptr<Problem> problem() {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"p", "q", "done"});
  pr->initial.known.insert(~done);
  pr->add_action("a", Formula(true), {{q, done}, {p, q}, {Formula(true), ~p}});
  pr->add_sensing_action("look", Formula(true), 1);
  return pr;
}

Situation situation_in(const std::shared_ptr<Problem>& pr) {
  const auto run = std::make_shared<Run>();
  return {std::make_shared<ExplicitBelief>(pr, 16, run), {}, {}};
}

World world(const Situation& situation, Literal first, Literal second) {
  return *situation.belief->world({first, second});
}

}  // namespace

TEST_CASE("the worlds to plan for are the sample and the witnesses, each once") {
  Situation s = situation_in(problem());
  const World w1 = world(s, p, q), w2 = world(s, ~p, q), w3 = world(s, p, ~q);
  s.sample = {w2, w1};
  s.witnesses = {w1, w3};
  CHECK(s.worlds() == std::vector<World>{w2, w1, w3});
}

TEST_CASE("a witness is a new possible world in which the formula fails") {
  Situation s = situation_in(problem());
  CHECK(s.add_witness(p));
  CHECK(s.add_witness(~p));
  CHECK_FALSE(s.add_witness(~done));
  REQUIRE(s.witnesses.size() == 2);
  CHECK_FALSE(s.witnesses[0].current[0]);
  CHECK(s.witnesses[1].current[0]);
  CHECK_THROWS_AS(s.add_witness(p), std::logic_error);  // the same world again
  s.sample.swap(s.witnesses);
  CHECK_THROWS_AS(s.add_witness(p), std::logic_error);
}

TEST_CASE("every action takes all worlds of the sample and all witnesses along") {
  const auto pr = problem();
  Situation s = situation_in(pr);
  s.sample = {world(s, p, ~q), world(s, ~p, ~q)};
  s.witnesses = {world(s, ~p, q), world(s, p, q)};
  const Situation next = s.after(*pr, 0), last = next.after(*pr, 0);
  const auto with = [](const World& before, const std::vector<Literal>& now) {
    State current(3);
    for (Literal l : now) current.assign(l);
    return World{before.initial, current};
  };
  CHECK(next.sample == std::vector<World>{with(s.sample[0], {q}), with(s.sample[1], {})});
  CHECK(last.sample == std::vector<World>{with(s.sample[0], {q, done}), with(s.sample[1], {})});
  CHECK(next.witnesses == std::vector<World>{with(s.witnesses[0], {q, done}), with(s.witnesses[1], {q, done})});
  CHECK(last.witnesses == next.witnesses);
  CHECK(next.knows(*pr, ~p));
  CHECK(next.knows_value(*pr, 0));
  CHECK(next.after(~p).sample == next.sample);  // whatever p was initially
}

TEST_CASE("an observation keeps the worlds that agree, and the sample only if s' does") {
  const auto pr = problem();
  Situation s = situation_in(pr);
  const World with = world(s, p, q), without = world(s, p, ~q);
  s.sample = {with, without};
  s.witnesses = {without, with};
  const Situation as_predicted = s.after(q), surprise = s.after(~q);
  CHECK(as_predicted.sample == std::vector<World>{with});
  CHECK(as_predicted.witnesses == std::vector<World>{with});
  CHECK(surprise.sample.empty());
  CHECK(surprise.witnesses == std::vector<World>{without});
}

TEST_CASE("a formula that holds in all worlds but one is not known, even if these are all at hand") {
  auto pr = std::make_shared<Problem>(std::vector<std::string>{"a", "b", "c", "d"});
  const Formula any =
      pr->formulas.disjunction({Literal(0, true), Literal(1, true), Literal(2, true), Literal(3, true)});
  Situation s = situation_in(pr);
  s.sample = ExplicitBelief(pr, 16, std::make_shared<Run>()).worlds();
  s.sample.erase(s.sample.begin());  // in the first one, no fact is true
  CHECK_FALSE(s.knows(*pr, any));
}

TEST_CASE("knowing a formula, a value, and a formula under assumptions") {
  const auto pr = problem();
  const Situation s = situation_in(pr);
  CHECK_FALSE(s.knows(*pr, p));
  CHECK_FALSE(s.knows_value(*pr, 0));
  CHECK(s.knows_value(*pr, 2));
  // After "a", q is false only where both were false: seeing it settles what p was.
  const Situation after = s.after(*pr, 0).after(~q);
  CHECK(after.belief->world({p})->initial[0] == false);
  Situation with_sample = s.after(*pr, 0);
  with_sample.sample = {world(with_sample, p, q), world(with_sample, ~p, ~q)};
  CHECK(with_sample.knows(*pr, ~p, {q}));
  CHECK(with_sample.knows(*pr, q, {q}));  // also if q is false in one of the worlds
  CHECK_FALSE(with_sample.knows(*pr, ~q, {q}));
  Situation with_witness = s;
  with_witness.witnesses = {world(s, p, ~q)};
  CHECK(with_witness.knows(*pr, q, {p, q}));  // also if one of the assumptions is false in one of the worlds
  CHECK(with_witness.knows(*pr, q, {q, p}));
}
