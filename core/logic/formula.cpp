// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic/formula.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace cpor {

FormulaPool::FormulaPool(int facts) : atoms_(static_cast<std::uint32_t>(facts) + 1), begin_{0} {}

FormulaPool::Kind FormulaPool::kind(Formula f) const {
  if (f.node() == 0) return Kind::Constant;
  if (f.node() < atoms_) return Kind::Literal;
  return f.negated() ? Kind::Disjunction : Kind::Conjunction;
}

std::vector<Formula> FormulaPool::parts(Formula f) const {
  std::vector<Formula> result;
  for_each_part(f, [&](Formula part) { result.push_back(part); });
  return result;
}

std::vector<Formula> FormulaPool::conjuncts(Formula f) const {
  return kind(f) == Kind::Conjunction ? parts(f) : std::vector<Formula>{f};
}

std::size_t FormulaPool::hash_parts(const Formula* first, const Formula* last) const {
  std::uint64_t h = static_cast<std::uint64_t>(last - first);
  for (const Formula* part = first; part != last; ++part) h = (h ^ part->code_) * 0x9E3779B97F4A7C15u, h ^= h >> 32;
  return static_cast<std::size_t>(h);
}

Formula FormulaPool::conjunction(const std::vector<Formula>& parts) {
  std::vector<Formula> flat;
  for (Formula part : parts) {
    if (kind(part) == Kind::Conjunction && !is_one_part(part)) {
      for_each_part(part, [&](Formula inner) { flat.push_back(inner); });
    } else if (part != Formula(true)) {
      flat.push_back(part);
    }
  }
  std::sort(flat.begin(), flat.end());
  flat.erase(std::unique(flat.begin(), flat.end()), flat.end());
  for (std::size_t i = 0; i < flat.size(); ++i) {
    if (flat[i] == Formula(false) || (i > 0 && flat[i] == ~flat[i - 1])) return Formula(false);
  }
  if (flat.empty()) return Formula(true);
  if (flat.size() == 1) return flat.front();

  return node_of(flat);
}

Formula FormulaPool::node_of(const std::vector<Formula>& parts) {
  const std::size_t hash = hash_parts(parts.data(), parts.data() + parts.size());
  const auto [first, last] = nodes_by_hash_.equal_range(hash);
  for (auto it = first; it != last; ++it) {
    const std::size_t k = it->second - atoms_;
    if (std::equal(parts.begin(), parts.end(), parts_.begin() + begin_[k], parts_.begin() + begin_[k + 1])) {
      return Formula::from_code(2 * it->second);
    }
  }
  const std::uint32_t node = narrow<std::uint32_t>(2 * size() + 1) / 2;  // the codes of the formulas have to fit
  const std::uint32_t end = narrow<std::uint32_t>(parts_.size() + parts.size());
  parts_.insert(parts_.end(), parts.begin(), parts.end());
  begin_.push_back(end);
  nodes_by_hash_.emplace(hash, node);
  return Formula::from_code(2 * node);
}

Formula FormulaPool::as_one_part(Formula f) {
  constexpr std::size_t kCopied = 16;  // a copy of so few parts takes about as much memory as a node
  if (is_one_part(f) || parts(f).size() <= kCopied) return f;
  return f.negated() ? ~node_of({~f}) : node_of({f});
}

Formula FormulaPool::disjunction(std::vector<Formula> parts) {
  for (Formula& part : parts) part = ~part;
  return ~conjunction(parts);
}

template <class Skip, class Visit>
void FormulaPool::post_order(Formula f, Skip&& skip, Visit&& visit) const {
  std::vector<std::pair<std::uint32_t, bool>> stack{{f.node(), false}};  // (node, parts done)
  while (!stack.empty()) {
    const auto [node, parts_done] = stack.back();
    stack.pop_back();
    if (skip(node)) continue;
    if (parts_done) {
      visit(node);
      continue;
    }
    stack.emplace_back(node, true);
    for_each_part(Formula::from_code(2 * node), [&](Formula part) { stack.emplace_back(part.node(), false); });
  }
}

Formula FormulaPool::substitute(const FormulaPool& from, Formula f, const std::function<Formula(int)>& replacement,
                                Memo& memo) {
  const auto image = [&](Formula part) {
    const Formula of_node = memo.at(part.node());
    return part.negated() ? ~of_node : of_node;
  };
  from.post_order(
      f, [&](std::uint32_t node) { return memo.count(node) > 0; },
      [&](std::uint32_t node) {
        Formula result(true);
        if (node >= from.atoms_) {
          std::vector<Formula> parts;
          from.for_each_part(Formula::from_code(2 * node), [&](Formula part) { parts.push_back(image(part)); });
          result = conjunction(parts);
          if (from.is_one_part(Formula::from_code(2 * node))) result = as_one_part(result);
        } else if (node > 0) {
          result = replacement(static_cast<int>(node) - 1);
        }
        memo.emplace(node, result);
      });
  return image(f);
}

Formula FormulaPool::simplify(Formula f, const LiteralSet& known, Memo& memo) {
  return substitute(
      f,
      [&](int fact) {
        const std::optional<bool> value = known.value(fact);
        return value ? Formula(*value) : Formula(Literal(fact, true));
      },
      memo);
}

std::optional<bool> FormulaPool::value_of(Formula f, const std::function<std::optional<bool>(int)>& value,
                                          const Values& values) const {
  std::optional<bool> v = true;
  if (f.node() >= atoms_) {
    v = values.at(f.node());
  } else if (f.node() > 0) {
    v = value(static_cast<int>(f.node()) - 1);
  }
  return v && f.negated() ? !*v : v;
}

FormulaPool::Values FormulaPool::values_below(Formula f, const std::function<std::optional<bool>(int)>& value) const {
  Values values;
  post_order(
      f, [&](std::uint32_t node) { return node < atoms_ || values.count(node) > 0; },
      [&](std::uint32_t node) {
        std::optional<bool> all = true;
        for_each_part(Formula::from_code(2 * node), [&](Formula part) {
          if (all == false) return;
          const std::optional<bool> v = value_of(part, value, values);
          if (v != true) all = v;
        });
        values.emplace(node, all);
      });
  return values;
}

std::optional<bool> FormulaPool::evaluate(Formula f, const std::function<std::optional<bool>(int)>& value) const {
  return value_of(f, value, values_below(f, value));
}

bool FormulaPool::prove(Formula f, const LiteralSet& known, LiteralSet& proof) const {
  const auto value = [&](int fact) { return known.value(fact); };
  const Values values = values_below(f, value);
  const auto is_true = [&](Formula g) { return value_of(g, value, values) == true; };
  if (!is_true(f)) return false;
  std::set<Formula> used{f};
  for (std::vector<Formula> open{f}; !open.empty();) {
    const Formula g = open.back();
    open.pop_back();
    if (kind(g) == Kind::Literal) proof.insert(literal(g));
    std::vector<Formula> needed = parts(g);
    if (kind(g) == Kind::Disjunction) needed = {*std::find_if(needed.begin(), needed.end(), is_true)};
    for (Formula part : needed) {
      if (used.insert(part).second) open.push_back(part);
    }
  }
  return true;
}

std::optional<std::vector<Literal>> FormulaPool::as_literals(Formula f) const {
  switch (kind(f)) {
    case Kind::Constant:
      if (f == Formula(true)) return std::vector<Literal>{};
      return std::nullopt;
    case Kind::Literal:
      return std::vector<Literal>{literal(f)};
    case Kind::Disjunction:
      return std::nullopt;
    case Kind::Conjunction:
      break;
  }
  std::vector<Literal> literals;
  bool only_literals = true;
  for_each_part(f, [&](Formula part) {
    if (kind(part) == Kind::Literal) {
      literals.push_back(literal(part));
    } else {
      only_literals = false;
    }
  });
  if (!only_literals) return std::nullopt;
  return literals;
}

std::vector<int> FormulaPool::facts_of(Formula f) const {
  std::vector<int> facts;
  std::unordered_set<std::uint32_t> seen;
  post_order(
      f, [&](std::uint32_t node) { return seen.count(node) > 0; },
      [&](std::uint32_t node) {
        seen.insert(node);
        if (node > 0 && node < atoms_) facts.push_back(static_cast<int>(node) - 1);
      });
  std::sort(facts.begin(), facts.end());
  return facts;
}

Formula FormulaPool::from_postfix(const std::vector<int>& tokens) {
  std::vector<Formula> stack;
  std::vector<Formula> completed;  // by each token
  completed.reserve(tokens.size());
  for (int token : tokens) {
    if (token >= 0) {
      const int part = token / 2 - facts();
      if (part < 0) {
        stack.emplace_back(Literal::from_code(token));
      } else if (static_cast<std::size_t>(part) < completed.size()) {
        stack.push_back(token % 2 == 0 ? completed[part] : ~completed[part]);
      } else {
        throw std::invalid_argument("a formula names a fact that does not exist");
      }
    } else {
      const std::size_t operands = token == kNot ? 1 : static_cast<std::size_t>((-2 - token) / 2);
      if (stack.size() < operands) throw std::invalid_argument("an operator of a formula lacks an operand");
      const auto first = stack.end() - static_cast<std::ptrdiff_t>(operands);
      const std::vector<Formula> parts(first, stack.end());
      stack.erase(first, stack.end());
      if (token == kNot) {
        stack.push_back(~parts.front());
      } else {
        stack.push_back(token % 2 == 0 ? conjunction(parts) : disjunction(parts));
      }
    }
    completed.push_back(stack.back());
  }
  if (stack.size() != 1) throw std::invalid_argument("the tokens are not one formula");
  return stack.front();
}

std::vector<int> FormulaPool::to_postfix(Formula f) const {
  std::vector<int> tokens;
  std::unordered_map<std::uint32_t, Literal> written;       // by node: how later tokens name its conjunction
  std::vector<std::pair<Formula, bool>> stack{{f, false}};  // (formula, operands written)
  while (!stack.empty()) {
    const auto [g, operands_written] = stack.back();
    stack.pop_back();
    const auto name = written.find(g.node());
    if (kind(g) == Kind::Literal) {
      tokens.push_back(literal(g).code());
    } else if (name != written.end()) {
      tokens.push_back((g.negated() ? ~name->second : name->second).code());
    } else if (operands_written) {
      const std::size_t count = parts(g).size();
      written.emplace(g.node(), Literal(narrow<int>(facts() + tokens.size()), !g.negated()));
      tokens.push_back(g.negated() ? disjunction_token(count) : conjunction_token(count));
    } else {
      stack.emplace_back(g, true);
      const std::vector<Formula> operands = parts(g);
      for (auto operand = operands.rbegin(); operand != operands.rend(); ++operand) stack.emplace_back(*operand, false);
    }
  }
  return tokens;
}

void FormulaPool::truncate(std::size_t size) {
  while (this->size() > size) {
    const auto node = static_cast<std::uint32_t>(this->size() - 1);
    const std::size_t hash = hash_parts(parts_.data() + begin_[begin_.size() - 2], parts_.data() + begin_.back());
    const auto [first, last] = nodes_by_hash_.equal_range(hash);
    const auto entry = std::find_if(first, last, [&](const auto& e) { return e.second == node; });
    if (entry != last) nodes_by_hash_.erase(entry);
    begin_.pop_back();
  }
  parts_.erase(parts_.begin() + begin_.back(), parts_.end());
}

void FormulaPool::keep_only(std::size_t size, const std::vector<std::vector<Formula>*>& used) {
  const auto for_each_operand = [&](std::size_t node, auto&& visit) {
    for (std::uint32_t i = begin_[node - atoms_]; i < begin_[node - atoms_ + 1]; ++i) visit(parts_[i]);
  };
  std::vector<bool> stays(this->size());
  std::fill(stays.begin(), stays.begin() + static_cast<std::ptrdiff_t>(size), true);
  for (const std::vector<Formula>* formulas : used) {
    for (Formula f : *formulas) stays[f.node()] = true;
  }
  for (std::size_t node = this->size(); node-- > size;) {  // the parts of a node are numbered before it
    if (stays[node]) for_each_operand(node, [&](Formula part) { stays[part.node()] = true; });
  }

  FormulaPool kept(facts());
  std::vector<std::uint32_t> new_node(this->size());
  const auto moved = [&](Formula f) { return Formula::from_code(2 * new_node[f.node()] + (f.negated() ? 1 : 0)); };
  for (std::uint32_t node = 0; node < this->size(); ++node) {
    if (node < atoms_) {
      new_node[node] = node;
    } else if (stays[node]) {
      std::vector<Formula> parts;
      for_each_operand(node, [&](Formula part) { parts.push_back(moved(part)); });
      new_node[node] = kept.node_of(parts).node();
    }
  }
  *this = std::move(kept);
  for (std::vector<Formula>* formulas : used) {
    for (Formula& f : *formulas) f = moved(f);
  }
}

}  // namespace cpor
