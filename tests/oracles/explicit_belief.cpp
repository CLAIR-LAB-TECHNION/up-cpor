// SPDX-License-Identifier: GPL-3.0-or-later
#include "oracles/explicit_belief.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "model/transition.hpp"
#include "util/errors.hpp"

namespace cpor {

namespace {

/// Enumerates the initial states of a problem by backtracking: gives one hidden fact after another a value and turns
/// back when a constraint is violated. The next fact is one of the undecided constraint with the fewest facts left,
/// so a value that a constraint forces is found at once.
class InitialStates {
 public:
  InitialStates(const Problem& problem, Deadline& deadline)
      : deadline_(deadline), values_(problem.facts()), constraints_of_(problem.facts()) {
    for (int fact = 0; fact < problem.facts(); ++fact) {
      if (problem.is_hidden(fact)) {
        hidden_.push_back(fact);
      } else {
        values_[fact] = problem.initial.known.contains({fact, true});
      }
    }
    const FormulaPool& formulas = problem.formulas;
    const auto add_formula = [&](Formula f) {
      add_constraint(formulas.facts_of(f),
                     [this, &formulas, f] { return formulas.evaluate(f, [this](int fact) { return values_[fact]; }); });
    };
    for (Formula f : problem.initial.constraints) {
      if (formulas.kind(f) == FormulaPool::Kind::Conjunction) {
        for (Formula part : formulas.parts(f)) add_formula(part);
      } else {
        add_formula(f);
      }
    }
    for (const std::vector<Literal>& oneof : problem.initial.oneofs) {
      std::vector<int> facts(oneof.size());
      std::transform(oneof.begin(), oneof.end(), facts.begin(), [](Literal l) { return l.fact(); });
      add_constraint(std::move(facts), [this, &oneof] { return exactly_one(oneof); });
    }
  }

  /// In no particular order. Throws UnsupportedProblem if there are more than `limit`.
  std::vector<State> enumerate(std::size_t limit) {
    std::vector<State> states;
    std::vector<int> path;  // the facts that were given a value, false before true
    while (true) {
      deadline_.check();
      if (possible_) {
        if (const std::optional<int> fact = next_fact()) {
          path.push_back(*fact);
          assign(*fact, false);
          continue;
        }
        if (states.size() == limit) {
          throw UnsupportedProblem("the problem has more than " + std::to_string(limit) + " initial states");
        }
        states.push_back(state());
      }
      while (!path.empty() && values_[path.back()] == true) {
        unassign(path.back());
        path.pop_back();
      }
      if (path.empty()) return states;
      unassign(path.back());
      assign(path.back(), true);
    }
  }

 private:
  struct Constraint {
    std::function<std::optional<bool>()> value;  // three-valued, from values_
    std::vector<int> facts;                      // the hidden ones
    std::size_t open;                            // how many of them have no value
    std::optional<int> decided_by;               // the fact whose value decided the constraint
  };

  void add_constraint(std::vector<int> facts, std::function<std::optional<bool>()> value) {
    if (const std::optional<bool> decided = value()) {
      possible_ = possible_ && *decided;
      return;
    }
    facts.erase(std::remove_if(facts.begin(), facts.end(), [&](int fact) { return values_[fact].has_value(); }),
                facts.end());
    for (int fact : facts) constraints_of_[fact].push_back(constraints_.size());
    const std::size_t open = facts.size();
    constraints_.push_back({std::move(value), std::move(facts), open, std::nullopt});
  }

  /// Three-valued, from values_.
  std::optional<bool> exactly_one(const std::vector<Literal>& literals) const {
    int holding = 0;
    bool undecided = false;
    for (Literal l : literals) {
      if (!values_[l.fact()]) {
        undecided = true;
      } else if (values_[l.fact()] == l.value()) {
        ++holding;
      }
    }
    if (holding > 1) return false;
    if (undecided) return std::nullopt;
    return holding == 1;
  }

  /// The fact to give a value next, or nothing if all have one.
  std::optional<int> next_fact() const {
    const Constraint* tightest = nullptr;
    for (const Constraint& constraint : constraints_) {
      if (!constraint.decided_by && (!tightest || constraint.open < tightest->open)) tightest = &constraint;
    }
    for (int fact : tightest ? tightest->facts : hidden_) {
      if (!values_[fact]) return fact;
    }
    return std::nullopt;
  }

  void assign(int fact, bool value) {
    values_[fact] = value;
    possible_ = true;
    for (std::size_t c : constraints_of_[fact]) {
      Constraint& constraint = constraints_[c];
      --constraint.open;
      if (constraint.decided_by || !possible_) continue;
      if (const std::optional<bool> decided = constraint.value()) {
        constraint.decided_by = fact;
        possible_ = *decided;
      }
    }
  }

  void unassign(int fact) {
    values_[fact].reset();
    for (std::size_t c : constraints_of_[fact]) {
      ++constraints_[c].open;
      if (constraints_[c].decided_by == fact) constraints_[c].decided_by.reset();
    }
  }

  State state() const {
    State state(static_cast<int>(values_.size()));
    for (int fact = 0; fact < state.facts(); ++fact) state.assign({fact, values_[fact] == true});
    return state;
  }

  Deadline& deadline_;
  std::vector<std::optional<bool>> values_;
  std::vector<int> hidden_;
  std::vector<Constraint> constraints_;
  std::vector<std::vector<std::size_t>> constraints_of_;  // by fact
  bool possible_ = true;                                  // no constraint is violated
};

bool comes_first(const World& a, const World& b) {
  const int facts = a.initial.facts();
  int fact = 0;
  while (fact < facts && a.initial[fact] == b.initial[fact]) ++fact;
  return fact < facts && b.initial[fact];
}

}  // namespace

ExplicitBelief::ExplicitBelief(std::shared_ptr<const Problem> problem, std::size_t max_worlds, std::shared_ptr<Run> run)
    : problem_(std::move(problem)), run_(std::move(run)) {
  for (const State& state : InitialStates(*problem_, run_->deadline).enumerate(max_worlds))
    worlds_.push_back({state, state});
  std::sort(worlds_.begin(), worlds_.end(), comes_first);
}

bool ExplicitBelief::entails(Formula f, const std::vector<Literal>& assuming) const {
  run_->deadline.check();
  return std::all_of(worlds_.begin(), worlds_.end(), [&](const World& world) {
    const auto fails = [&](Literal l) { return !world.current.satisfies(l); };
    return std::any_of(assuming.begin(), assuming.end(), fails) || holds(problem_->formulas, f, world.current);
  });
}

LiteralSet ExplicitBelief::known() const {
  LiteralSet known(problem_->facts());
  for (int fact = 0; fact < problem_->facts(); ++fact) {
    for (const Literal l : {Literal(fact, true), Literal(fact, false)}) {
      if (std::all_of(worlds_.begin(), worlds_.end(), [&](const World& w) { return w.current.satisfies(l); })) {
        known.insert(l);
      }
    }
  }
  return known;
}

Belief::Ptr ExplicitBelief::apply(int action) const {
  const Action& applied = problem_->actions.at(action);
  if (!entails(applied.precondition)) {
    throw std::logic_error("the precondition of " + applied.name + " does not hold in every possible state");
  }
  auto next = std::make_shared<ExplicitBelief>(*this);
  for (World& world : next->worlds_) world.current = progress(problem_->formulas, applied, world.current);
  return next;
}

Belief::Ptr ExplicitBelief::observe(Literal literal) const {
  auto next = std::make_shared<ExplicitBelief>(*this);
  std::vector<World>& worlds = next->worlds_;
  worlds.erase(std::remove_if(worlds.begin(), worlds.end(),
                              [&](const World& world) { return !world.current.satisfies(literal); }),
               worlds.end());
  return next;
}

std::optional<World> ExplicitBelief::world(const std::vector<Literal>& preferences,
                                           const std::vector<State>& excluding) const {
  run_->deadline.check();
  const std::set<State> excluded(excluding.begin(), excluding.end());
  std::vector<const World*> candidates;
  for (const World& world : worlds_) {
    if (excluded.count(world.initial) == 0) candidates.push_back(&world);
  }
  for (Literal preference : preferences) {
    std::vector<const World*> preferred;
    std::copy_if(candidates.begin(), candidates.end(), std::back_inserter(preferred),
                 [&](const World* world) { return world->initial.satisfies(preference); });
    if (!preferred.empty()) candidates = std::move(preferred);
  }
  if (candidates.empty()) return std::nullopt;
  return *candidates.front();
}

std::optional<World> ExplicitBelief::witness(Formula f) const {
  run_->deadline.check();
  const auto found = std::find_if(worlds_.begin(), worlds_.end(),
                                  [&](const World& world) { return !holds(problem_->formulas, f, world.current); });
  if (found == worlds_.end()) return std::nullopt;
  return *found;
}

}  // namespace cpor
