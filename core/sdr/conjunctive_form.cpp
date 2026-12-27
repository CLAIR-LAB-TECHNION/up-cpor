// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/conjunctive_form.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

#include "model/transition.hpp"
#include "util/narrow.hpp"

namespace cpor {

namespace {

using Kind = FormulaPool::Kind;
using Literals = std::vector<Literal>;

/// Literals and disjunctions that all have to hold.
struct Conjunction {
  Literals literals;
  std::vector<Formula> disjunctions;
};

/// Adds `formulas` to `conjunction` and simplifies its parts under each other. `holds` are the literals of the
/// conjunction and those that hold anyway. Returns false if there is a contradiction.
bool conjoin(const FormulaPool& pool, std::vector<Formula> formulas, LiteralSet& holds, Conjunction& conjunction,
             Deadline& deadline) {
  const auto value_of_fact = [&](int fact) -> std::optional<bool> {
    if (holds.contains({fact, true})) return true;
    if (holds.contains({fact, false})) return false;
    return std::nullopt;
  };
  // A disjunction with a true part holds, and one with a single part that is not false is that part.
  const auto is_decided = [&](Formula disjunction) {
    deadline.check();
    std::vector<Formula> open;
    for (Formula part : pool.parts(disjunction)) {
      const std::optional<bool> value = pool.evaluate(part, value_of_fact);
      if (value == true) return true;
      if (!value) open.push_back(part);
    }
    if (open.size() > 1) return false;
    formulas.push_back(open.empty() ? Formula(false) : open.front());
    return true;
  };
  std::vector<Formula>& disjunctions = conjunction.disjunctions;
  std::set<Formula> added(disjunctions.begin(), disjunctions.end());
  while (!formulas.empty()) {
    const Formula f = formulas.back();
    formulas.pop_back();
    if (!added.insert(f).second) {
      // Several disjunctions can come down to the same part.
    } else if (pool.kind(f) == Kind::Disjunction) {
      disjunctions.push_back(f);
    } else if (pool.kind(f) == Kind::Conjunction) {
      for (Formula part : pool.parts(f)) formulas.push_back(part);
    } else if (f == Formula(false)) {
      return false;
    } else if (f != Formula(true)) {
      const Literal l = pool.literal(f);
      if (holds.contains(~l)) return false;
      if (!holds.contains(l)) conjunction.literals.push_back(l);
      holds.insert(l);
    }
    if (!formulas.empty()) continue;
    deadline.check();
    disjunctions.erase(std::remove_if(disjunctions.begin(), disjunctions.end(), is_decided), disjunctions.end());
  }
  return true;
}

/// The conjunctions and disjunctions among `formulas` and their parts at every depth. Parts come first.
std::set<Formula> compounds_in(const FormulaPool& pool, std::vector<Formula> formulas) {
  std::set<Formula> compounds;
  while (!formulas.empty()) {
    const Formula f = formulas.back();
    formulas.pop_back();
    const bool is_compound = pool.kind(f) == Kind::Conjunction || pool.kind(f) == Kind::Disjunction;
    if (!is_compound || !compounds.insert(f).second) continue;
    for (Formula part : pool.parts(f)) formulas.push_back(part);
  }
  return compounds;
}

/// The number of `formulas` and of their parts at every depth.
std::size_t size_of(const FormulaPool& pool, const std::vector<Formula>& formulas) {
  std::size_t size = formulas.size();
  for (Formula f : compounds_in(pool, formulas)) size += pool.parts(f).size();
  return size;
}

/// The terms of the disjunctive normal form of `condition`, which conjoin() has built with `holds`. Nothing if the
/// branches of the search for them are together more than `growth` times as large as the condition.
std::optional<std::vector<Literals>> distribute(const FormulaPool& pool, const Conjunction& condition,
                                                const LiteralSet& holds, std::size_t growth, Deadline& deadline) {
  struct Branch {
    LiteralSet holds;
    Conjunction term;
  };
  std::vector<Literals> terms;
  std::vector<Branch> open{{holds, condition}};
  const std::size_t limit = growth * (condition.literals.size() + size_of(pool, condition.disjunctions));
  std::size_t size = 0;
  while (!open.empty()) {
    Branch branch = std::move(open.back());
    open.pop_back();
    if (branch.term.disjunctions.empty()) {
      terms.push_back(std::move(branch.term.literals));
      continue;
    }
    const Formula disjunction = branch.term.disjunctions.back();
    branch.term.disjunctions.pop_back();
    for (Formula part : pool.parts(disjunction)) {
      Branch next = branch;
      const bool is_possible = conjoin(pool, {part}, next.holds, next.term, deadline);
      size += 1 + next.term.literals.size() + next.term.disjunctions.size();
      if (size > limit) return std::nullopt;
      if (is_possible) open.push_back(std::move(next));
    }
  }
  return terms;
}

/// The effects of an operator, grouped by their conditions.
class Effects {
 public:
  void add(Literals condition, Literal set) {
    std::sort(condition.begin(), condition.end());
    sets_[std::move(condition)].push_back(set);
  }

  std::vector<ConjunctiveForm::Effect> list() const {
    std::vector<ConjunctiveForm::Effect> effects;
    effects.reserve(sets_.size());
    for (const auto& [condition, set] : sets_) effects.push_back({condition, set});
    return effects;
  }

 private:
  std::map<Literals, Literals> sets_;
};

/// Makes `literal` true if all of `condition` hold. Distribution starts with the first formula, so one that decides
/// much about the others comes first.
struct Update {
  std::vector<Formula> condition;
  Literal literal;
};

/// What `action` does to its facts and to the variables with a definition. The formulas are over all of these.
std::vector<Update> updates_of(FormulaPool& pool, Action action, const std::vector<Literals>& definitions,
                               Deadline& deadline) {
  std::vector<Update> updates;
  LiteralSet written(pool.facts());
  const auto is_written = [&](Literal l) { return written.contains({l.fact(), true}); };
  for (const Write& write : action.writes) {
    const Literal positive(write.fact, true);
    updates.push_back({{write.add}, positive});
    updates.push_back({{write.del, ~write.add}, ~positive});
    written.insert(positive);
  }
  FormulaPool::Memo memo;
  int variable = pool.facts() - static_cast<int>(definitions.size());
  for (const Literals& parts : definitions) {
    const Literal positive(variable++, true);
    if (std::none_of(parts.begin(), parts.end(), is_written)) continue;
    deadline.check();
    const Formula after = regress(pool, action, pool.conjunction({parts.begin(), parts.end()}), memo);
    updates.push_back({{after}, positive});
    // Only a variable that is true has to become false, and then its parts are true. This decides most of them.
    LiteralSet before(pool.facts());
    for (Literal part : parts) before.insert(part);
    const Formula falsified = pool.simplify(~after, before);
    updates.push_back({{falsified}, ~positive});
    if (falsified != ~after) updates.back().condition.push_back(positive);
    action.writes.push_back({positive.fact(), after, Formula(true)});
    written.insert(positive);
  }
  return updates;
}

/// Variables for disjunctions, and the effects that set those that hold, by level: an effect reads only variables of
/// lower levels.
struct Evaluation {
  std::map<Formula, Literal> variables;
  std::vector<Effects> levels;
};

/// Numbers the variables from `variables` on, which it increases.
Evaluation evaluate(const FormulaPool& pool, const std::vector<Formula>& disjunctions, int& variables) {
  Evaluation result;
  std::map<Formula, std::size_t> level_of;
  for (Formula f : compounds_in(pool, disjunctions)) {
    if (pool.kind(f) != Kind::Disjunction) continue;
    std::size_t level = 0;
    std::vector<Literals> conditions;
    for (Formula part : pool.parts(f)) {
      Literals& condition = conditions.emplace_back();
      for (Formula g : pool.kind(part) == Kind::Literal ? std::vector<Formula>{part} : pool.parts(part)) {
        if (pool.kind(g) == Kind::Literal) {
          condition.push_back(pool.literal(g));
        } else {
          condition.push_back(result.variables.at(g));
          level = std::max(level, level_of.at(g) + 1);
        }
      }
    }
    const Literal holds(variables++, true);
    if (level == result.levels.size()) result.levels.emplace_back();
    for (Literals& condition : conditions) result.levels[level].add(std::move(condition), holds);
    result.variables.emplace(f, holds);
    level_of.emplace(f, level);
  }
  return result;
}

/// Builds operators together with the helper operators that run directly before them.
class OperatorBuilder {
 public:
  /// Adds the helper operators to `operators` and numbers new variables from `variables` on, which it increases.
  OperatorBuilder(const FormulaPool& pool, std::size_t growth, int& variables,
                  std::vector<ConjunctiveForm::Operator>& operators, Deadline& deadline)
      : pool_(pool),
        growth_(growth),
        variables_(variables),
        operators_(operators),
        deadline_(deadline),
        busy_(variables_++, true) {}

  /// The operator that requires `precondition` and makes `updates`. Its action is still missing.
  ConjunctiveForm::Operator build(const Conjunction& precondition, const std::vector<Update>& updates) {
    LiteralSet known(pool_.facts());
    for (Literal l : precondition.literals) known.insert(l);
    std::vector<Formula> disjunctions = precondition.disjunctions;
    Effects effects;
    std::vector<std::pair<Conjunction, Literal>> undistributed;
    for (const Update& update : updates) {
      LiteralSet holds = known;
      Conjunction condition;
      if (!conjoin(pool_, update.condition, holds, condition, deadline_)) continue;
      if (std::optional<std::vector<Literals>> terms = distribute(pool_, condition, holds, growth_, deadline_)) {
        for (Literals& term : *terms) effects.add(std::move(term), update.literal);
      } else {
        disjunctions.insert(disjunctions.end(), condition.disjunctions.begin(), condition.disjunctions.end());
        undistributed.emplace_back(std::move(condition), update.literal);
      }
    }

    ConjunctiveForm::Operator op;
    op.precondition = precondition.literals;
    op.precondition.push_back(~busy_);
    const Evaluation evaluation = evaluate(pool_, disjunctions, variables_);
    for (Effects level : evaluation.levels) {
      const Literal next(variables_++, true);
      level.add({}, next);
      level.add({}, ~op.precondition.back());
      operators_.push_back({std::nullopt, std::move(op.precondition), level.list(), std::nullopt});
      op.precondition = {next};
    }
    if (!evaluation.levels.empty()) {
      effects.add({}, ~busy_);
      effects.add({}, ~op.precondition.back());
      for (const auto& [f, holds] : evaluation.variables) effects.add({}, ~holds);
    }
    for (Formula f : precondition.disjunctions) op.precondition.push_back(evaluation.variables.at(f));
    for (auto& [condition, literal] : undistributed) {
      for (Formula f : condition.disjunctions) condition.literals.push_back(evaluation.variables.at(f));
      effects.add(std::move(condition.literals), literal);
    }
    op.effects = effects.list();
    return op;
  }

 private:
  const FormulaPool& pool_;
  std::size_t growth_;
  int& variables_;
  std::vector<ConjunctiveForm::Operator>& operators_;
  Deadline& deadline_;
  Literal busy_;  // between a helper operator and the operator that it runs for
};

/// Those of the `required` disjunctions that the actions keep up to date. The conditions that this takes are together
/// at most about `growth` times as large as the problem.
std::vector<Formula> disjunctions_to_keep(const Problem& problem, const std::vector<Formula>& required,
                                          std::size_t growth, Deadline& deadline) {
  struct Upkeep {
    std::vector<int> actions;  // those that write a fact of the formula
    std::size_t size = 0;      // about that of the conditions under which they change its value
  };
  const FormulaPool& pool = problem.formulas;
  std::map<Formula, Upkeep> upkeep;  // of a formula and its negation, under the smaller of the two
  std::size_t problem_size = size_of(pool, {problem.goal});
  for (std::size_t a = 0; a < problem.actions.size(); ++a) {
    deadline.check();
    std::vector<Formula> formulas{problem.actions[a].precondition};
    for (const Write& write : problem.actions[a].writes) {
      Upkeep& of_fact = upkeep[Literal(write.fact, true)];
      of_fact.actions.push_back(narrow<int>(a));
      of_fact.size += size_of(pool, {write.add, write.del});
      formulas.insert(formulas.end(), {write.add, write.del});
    }
    problem_size += size_of(pool, formulas);
  }
  for (Formula f : compounds_in(pool, required)) {
    const std::vector<Formula> parts = pool.parts(f);
    deadline.check();
    Upkeep of_f;
    std::vector<int>& actions = of_f.actions;
    for (Formula part : parts) {
      const Upkeep& of_part = upkeep[std::min(part, ~part)];
      actions.insert(actions.end(), of_part.actions.begin(), of_part.actions.end());
      of_f.size += of_part.size;
    }
    std::sort(actions.begin(), actions.end());
    actions.erase(std::unique(actions.begin(), actions.end()), actions.end());
    of_f.size += actions.size() * parts.size();
    upkeep[std::min(f, ~f)] = std::move(of_f);
  }
  std::size_t left = growth * problem_size;
  std::vector<Formula> kept;
  for (Formula disjunction : required) {
    deadline.check();
    std::size_t size = 0;
    for (Formula f : compounds_in(pool, {disjunction})) size += upkeep.at(std::min(f, ~f)).size;
    if (size > left) continue;
    left -= size;
    kept.push_back(disjunction);
  }
  return kept;
}

}  // namespace

ConjunctiveForm::ConjunctiveForm(const Problem& problem, Deadline& deadline, std::size_t growth)
    : facts_(problem.facts()) {
  // What each action and, last, the goal require; nothing if it is a contradiction.
  std::vector<std::optional<Conjunction>> required;
  std::set<Formula> disjunctions;
  const auto require = [&](Formula f) {
    LiteralSet holds(facts_);
    Conjunction conjunction;
    const bool possible = conjoin(problem.formulas, {f}, holds, conjunction, deadline);
    if (possible) disjunctions.insert(conjunction.disjunctions.begin(), conjunction.disjunctions.end());
    required.push_back(possible ? std::optional(std::move(conjunction)) : std::nullopt);
  };
  for (const Action& action : problem.actions) require(action.precondition);
  require(problem.goal);

  // The disjunctions to keep and their parts at every depth get variables. A disjunction is the negation of one.
  const std::vector<Formula> kept =
      disjunctions_to_keep(problem, {disjunctions.begin(), disjunctions.end()}, growth, deadline);
  std::map<Formula, Literal> literal_of;
  for (Formula f : compounds_in(problem.formulas, kept)) {
    if (literal_of.count(f) > 0) continue;
    const Formula conjunction = problem.formulas.kind(f) == Kind::Conjunction ? f : ~f;
    const Literal variable(narrow<int>(facts_ + definitions_.size()), true);
    Literals& definition = definitions_.emplace_back();
    for (Formula part : problem.formulas.parts(conjunction)) {
      const bool is_literal = problem.formulas.kind(part) == Kind::Literal;
      definition.push_back(is_literal ? problem.formulas.literal(part) : literal_of.at(part));
    }
    literal_of.emplace(conjunction, variable);
    literal_of.emplace(~conjunction, ~variable);
  }

  FormulaPool pool(narrow<int>(facts_ + definitions_.size()));
  const auto copy = [&](Formula f) {
    FormulaPool::Memo memo;
    return pool.substitute(problem.formulas, f, [](int fact) { return Literal(fact, true); }, memo);
  };
  for (std::optional<Conjunction>& conjunction : required) {
    if (!conjunction) continue;
    std::vector<Formula> without_variable;
    for (Formula f : conjunction->disjunctions) {
      deadline.check();
      const auto it = literal_of.find(f);
      if (it != literal_of.end()) {
        conjunction->literals.push_back(it->second);
      } else {
        without_variable.push_back(copy(f));
      }
    }
    conjunction->disjunctions = std::move(without_variable);
  }

  variables_ = pool.facts();
  OperatorBuilder builder(pool, growth, variables_, operators_, deadline);
  const std::size_t pool_size = pool.size();
  for (std::size_t a = 0; a < problem.actions.size(); ++a) {
    deadline.check();
    const std::optional<Conjunction>& precondition = required[a];
    if (!precondition) continue;
    pool.truncate(pool_size);
    Action action = problem.actions[a];
    for (Write& write : action.writes) write = {write.fact, copy(write.add), copy(write.del)};
    Operator op = builder.build(*precondition, updates_of(pool, std::move(action), definitions_, deadline));
    op.action = narrow<int>(a);
    op.observed = problem.actions[a].observed;
    operators_.push_back(std::move(op));
  }
  const std::optional<Conjunction>& goal = required.back();
  if (!goal) {
    goal_ = {Literal(variables_++, true)};
  } else if (goal->disjunctions.empty()) {
    goal_ = goal->literals;
  } else {  // what an operator without an action or effects would require
    goal_ = builder.build(*goal, {}).precondition;
  }
}

State ConjunctiveForm::extend(const State& state) const {
  State extended(variables_);
  for (int fact = 0; fact < facts_; ++fact) extended.assign({fact, state[fact]});
  int variable = facts_;
  for (const Literals& parts : definitions_) {
    const bool value = std::all_of(parts.begin(), parts.end(), [&](Literal l) { return extended.satisfies(l); });
    extended.assign({variable++, value});
  }
  return extended;
}

}  // namespace cpor
