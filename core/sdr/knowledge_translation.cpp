// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/knowledge_translation.hpp"

#include <algorithm>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <utility>

#include "util/narrow.hpp"

namespace cpor {

namespace {

using Literals = std::vector<Literal>;

/// The facts of a translation. Every variable has a fact that says it is true and one that says it is false: a pair
/// for each world if it is copied, and one for all worlds otherwise. In a world that is not refuted they are opposites.
class Facts {
 public:
  Facts(const std::vector<bool>& copied, std::size_t worlds) : copied_(copied) {
    for (bool is_copied : copied) {
      first_.push_back(count_);
      count_ = narrow<int>(count_ + (is_copied ? 2 * worlds : 2));
    }
    first_alive_ = count_ - 1;
    count_ = narrow<int>(count_ + worlds - 1);
  }

  int count() const { return count_; }
  bool is_copied(Literal l) const { return copied_[l.fact()]; }
  /// `l` holds in `world`.
  int holds(Literal l, int world) const {
    return first_[l.fact()] + (is_copied(l) ? 2 * world : 0) + (l.value() ? 0 : 1);
  }
  /// `world` is not refuted; s', which has number 0, never is.
  int alive(int world) const { return first_alive_ + world; }

 private:
  std::vector<bool> copied_;
  std::vector<int> first_;
  int first_alive_;
  int count_ = 0;
};

/// The variables that can differ between the worlds: those that do now and, repeatedly, those that an effect writes
/// whose condition reads such a variable.
///
/// Deviation: SDR §3.3 leaves out the copies of a fact only if its value is always known. Here it is enough that the
/// given worlds always agree on it.
std::vector<bool> variables_to_copy(const ConjunctiveForm& problem, const std::vector<State>& states,
                                    Deadline& deadline) {
  std::vector<const ConjunctiveForm::Effect*> effects;  // null once its variables are in `open`
  std::vector<std::vector<std::size_t>> effects_reading(static_cast<std::size_t>(problem.variables()));
  for (const ConjunctiveForm::Operator& op : problem.operators()) {
    for (const ConjunctiveForm::Effect& effect : op.effects) {
      for (Literal l : effect.condition) effects_reading[l.fact()].push_back(effects.size());
      effects.push_back(&effect);
    }
  }
  std::vector<int> open;
  for (int v = 0; v < problem.variables(); ++v) {
    const auto differs = [&](const State& s) { return s[v] != states.front()[v]; };
    if (std::any_of(states.begin(), states.end(), differs)) open.push_back(v);
  }
  std::vector<bool> copied(effects_reading.size());
  while (!open.empty()) {
    const int v = open.back();
    open.pop_back();
    if (copied[v]) continue;
    deadline.check();
    copied[v] = true;
    for (std::size_t e : effects_reading[v]) {
      const ConjunctiveForm::Effect* effect = std::exchange(effects[e], nullptr);
      if (!effect) continue;
      for (Literal l : effect->set) open.push_back(l.fact());
    }
  }
  return copied;
}

/// What can become true if nothing is ever deleted: the facts and, numbered after them, the operators of `task`, which
/// all have a precondition.
std::vector<bool> reachable(const ClassicalTask& task, Deadline& deadline) {
  // An operator is treated as a fact that its precondition adds and that all its effects need.
  struct Rule {
    std::size_t missing;
    const ClassicalTask::Effect* effect;  // null for the rule that adds an operator
    int op;
  };
  std::vector<Rule> rules;
  std::vector<std::vector<std::size_t>> rules_with(narrow<int>(task.facts + task.operators.size()));
  std::vector<int> open = task.initial;
  const auto add_rule = [&](const std::vector<int>& condition, const ClassicalTask::Effect* effect, int op) {
    for (int fact : condition) rules_with[fact].push_back(rules.size());
    rules.push_back({condition.size(), effect, op});
  };
  int op = task.facts;
  for (const ClassicalTask::Operator& o : task.operators) {
    add_rule(o.precondition, nullptr, op);
    for (const ClassicalTask::Effect& effect : o.effects) {
      rules_with[op].push_back(rules.size());
      add_rule(effect.condition, &effect, op);
      ++rules.back().missing;
    }
    ++op;
  }
  std::vector<bool> reached(rules_with.size());
  while (!open.empty()) {
    const int fact = open.back();
    open.pop_back();
    if (reached[fact]) continue;
    deadline.check();
    reached[fact] = true;
    for (std::size_t r : rules_with[fact]) {
      if (--rules[r].missing > 0) continue;
      if (rules[r].effect) {
        open.insert(open.end(), rules[r].effect->add.begin(), rules[r].effect->add.end());
      } else {
        open.push_back(rules[r].op);
      }
    }
  }
  return reached;
}

/// Removes the operators and effects that can never be used, as far as reachable() knows, and the facts that never
/// change or that no condition reads. The plans stay the same.
void prune(ClassicalTask& task, std::vector<int>& action_of_operator, Deadline& deadline) {
  const std::vector<bool> reached = reachable(task, deadline);
  const auto is_possible = [&](const std::vector<int>& condition) {
    return std::all_of(condition.begin(), condition.end(), [&](int fact) { return reached[fact]; });
  };
  std::vector<bool> read(static_cast<std::size_t>(task.facts));
  std::vector<bool> changes(static_cast<std::size_t>(task.facts), true);  // a fact of the goal may stay false forever
  for (int fact : task.initial) changes[fact] = false;
  for (int fact : task.goal) read[fact] = true;
  std::size_t kept = 0;
  for (std::size_t i = 0; i < task.operators.size(); ++i) {
    if (!reached[task.facts + i]) continue;
    ClassicalTask::Operator op = std::move(task.operators[i]);
    const auto is_unusable = [&](const ClassicalTask::Effect& effect) { return !is_possible(effect.condition); };
    op.effects.erase(std::remove_if(op.effects.begin(), op.effects.end(), is_unusable), op.effects.end());
    for (int fact : op.precondition) read[fact] = true;
    for (const ClassicalTask::Effect& effect : op.effects) {
      for (int fact : effect.condition) read[fact] = true;
      for (int fact : effect.del) changes[fact] = true;
    }
    action_of_operator[kept] = action_of_operator[i];
    task.operators[kept++] = std::move(op);
  }
  task.operators.resize(kept);
  action_of_operator.resize(kept);

  std::vector<int> number(read.size(), -1);
  task.facts = 0;
  for (std::size_t fact = 0; fact < read.size(); ++fact) {
    if (read[fact] && changes[fact]) number[fact] = task.facts++;
  }
  const auto renumber = [&](std::vector<int>& facts) {
    for (int& fact : facts) fact = number[fact];
    facts.erase(std::remove(facts.begin(), facts.end(), -1), facts.end());
  };
  renumber(task.initial);
  renumber(task.goal);
  for (ClassicalTask::Operator& op : task.operators) {
    renumber(op.precondition);
    for (ClassicalTask::Effect& effect : op.effects) {
      renumber(effect.condition);
      renumber(effect.add);
      renumber(effect.del);
    }
    const auto does_nothing = [](const ClassicalTask::Effect& e) { return e.add.empty() && e.del.empty(); };
    op.effects.erase(std::remove_if(op.effects.begin(), op.effects.end(), does_nothing), op.effects.end());
  }
}

}  // namespace

// Deviation: SDR §3.2 has facts for what is known, which merge actions derive when all worlds agree. Here an operator
// requires a literal in each world instead, so plans have no steps for reasoning. To satisfy this in a refuted world,
// its refutation makes every literal true there that anything requires, and switches off all later effects in it.
KnowledgeTranslation::KnowledgeTranslation(const ConjunctiveForm& problem, const std::vector<World>& worlds,
                                           Deadline& deadline) {
  if (worlds.empty()) throw std::invalid_argument("a translation needs at least one world");
  std::vector<State> states;
  states.reserve(worlds.size());
  for (const World& world : worlds) states.push_back(problem.extend(world.current));
  const int count = narrow<int>(worlds.size());
  const Facts facts(variables_to_copy(problem, states, deadline), worlds.size());
  task_.facts = facts.count();
  for (int w = 0; w < count; ++w) {
    for (int v = 0; v < problem.variables(); ++v) {
      const Literal l(v, states[w][v]);
      if (w == 0 || facts.is_copied(l)) task_.initial.push_back(facts.holds(l, w));
    }
    if (w > 0) task_.initial.push_back(facts.alive(w));
  }

  std::set<Literal> required;  // literals of copied variables
  const auto require = [&](const Literals& literals) {
    std::vector<int> condition;
    for (Literal l : literals) {
      if (facts.is_copied(l)) required.insert(l);
      for (int w = 0; w < (facts.is_copied(l) ? count : 1); ++w) condition.push_back(facts.holds(l, w));
    }
    return condition;
  };
  task_.goal = require(problem.goal());
  for (const ConjunctiveForm::Operator& op : problem.operators()) {
    task_.operators.push_back({require(op.precondition), {}});
    action_of_operator_.push_back(op.action.value_or(-1));
  }
  for (std::size_t i = 0; i < task_.operators.size(); ++i) {
    deadline.check();
    const ConjunctiveForm::Operator& op = problem.operators()[i];
    std::vector<ClassicalTask::Effect>& effects = task_.operators[i].effects;
    for (const ConjunctiveForm::Effect& effect : op.effects) {
      for (int w = 0; w < count; ++w) {
        ClassicalTask::Effect in_world;
        for (Literal l : effect.set) {
          if (w > 0 && !facts.is_copied(l)) continue;
          in_world.add.push_back(facts.holds(l, w));
          in_world.del.push_back(facts.holds(~l, w));
        }
        if (in_world.add.empty()) break;
        for (Literal l : effect.condition) in_world.condition.push_back(facts.holds(l, w));
        if (w > 0) in_world.condition.push_back(facts.alive(w));
        effects.push_back(std::move(in_world));
      }
    }
    if (!op.observed || !facts.is_copied({*op.observed, true})) continue;
    for (int w = 1; w < count; ++w) {
      for (bool value : {true, false}) {
        const Literal shown(*op.observed, value);
        ClassicalTask::Effect refutation{{facts.holds(shown, 0), facts.holds(~shown, w)}, {}, {facts.alive(w)}};
        for (Literal l : required) refutation.add.push_back(facts.holds(l, w));
        effects.push_back(std::move(refutation));
      }
    }
  }
  prune(task_, action_of_operator_, deadline);
}

std::vector<int> KnowledgeTranslation::actions_of(const std::vector<int>& plan) const {
  std::vector<int> actions;
  for (int op : plan) {
    const int action = action_of_operator_.at(op);
    if (action >= 0) actions.push_back(action);
  }
  return actions;
}

}  // namespace cpor
