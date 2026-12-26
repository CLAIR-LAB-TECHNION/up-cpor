// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/situation.hpp"

#include <algorithm>
#include <stdexcept>

#include "model/transition.hpp"

namespace cpor {

namespace {

bool contains(const std::vector<World>& worlds, const World& world) {
  return std::any_of(worlds.begin(), worlds.end(), [&](const World& w) { return w.initial == world.initial; });
}

std::vector<World> progress_all(const Problem& problem, int action, std::vector<World> worlds) {
  for (World& world : worlds) world.current = progress(problem.formulas, problem.actions[action], world.current);
  return worlds;
}

std::vector<World> agreeing(const std::vector<World>& worlds, Literal literal) {
  std::vector<World> result;
  std::copy_if(worlds.begin(), worlds.end(), std::back_inserter(result),
               [&](const World& world) { return world.current.satisfies(literal); });
  return result;
}

}  // namespace

std::vector<World> Situation::worlds() const {
  std::vector<World> result = sample;
  for (const World& witness : witnesses) {
    if (!contains(sample, witness)) result.push_back(witness);
  }
  return result;
}

bool Situation::knows(const Problem& problem, Formula f, const std::vector<Literal>& assuming) const {
  // The worlds at hand are possible, so one of them can refute without a query.
  for (const std::vector<World>* worlds : {&sample, &witnesses}) {
    for (const World& world : *worlds) {
      const bool counts =
          std::all_of(assuming.begin(), assuming.end(), [&](Literal l) { return world.current.satisfies(l); });
      if (counts && !holds(problem.formulas, f, world.current)) return false;
    }
  }
  return belief->entails(f, assuming);
}

bool Situation::knows_value(const Problem& problem, int fact) const {
  return knows(problem, Literal(fact, true)) || knows(problem, Literal(fact, false));
}

bool Situation::add_witness(Formula f) {
  const std::optional<World> witness = belief->witness(f);
  if (!witness) return false;
  if (contains(sample, *witness) || contains(witnesses, *witness)) {
    throw std::logic_error("a plan failed in a world that it was made for");
  }
  witnesses.push_back(*witness);
  return true;
}

Situation Situation::after(const Problem& problem, int action) const {
  Situation next{belief->apply(action), {}, {}};
  next.sample = progress_all(problem, action, sample);
  next.witnesses = progress_all(problem, action, witnesses);
  return next;
}

Situation Situation::after(Literal literal) const {
  Situation next{belief->observe(literal), {}, {}};
  if (!sample.empty() && sample.front().current.satisfies(literal)) next.sample = agreeing(sample, literal);
  next.witnesses = agreeing(witnesses, literal);
  return next;
}

}  // namespace cpor
