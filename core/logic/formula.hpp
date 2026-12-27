// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "logic/literal.hpp"
#include "util/narrow.hpp"

namespace cpor {

/// A formula of a FormulaPool, as a small value. Two formulas of one pool are equal if and only if they
/// have the same structure, and a formula comes after its parts in the order. Constants and literals mean the same in
/// every pool.
class Formula {
 public:
  explicit constexpr Formula(bool constant) : code_(constant ? 0 : 1) {}
  constexpr Formula(Literal l) : code_(l.code() + 2u) {}  // NOLINT(google-explicit-constructor): a literal is a formula

  constexpr Formula operator~() const { return from_code(code_ ^ 1); }
  friend constexpr bool operator==(Formula a, Formula b) { return a.code_ == b.code_; }
  friend constexpr bool operator!=(Formula a, Formula b) { return a.code_ != b.code_; }
  friend constexpr bool operator<(Formula a, Formula b) { return a.code_ < b.code_; }

 private:
  friend class FormulaPool;
  static constexpr Formula from_code(std::uint32_t code) {
    Formula f(true);
    f.code_ = code;
    return f;
  }
  constexpr std::uint32_t node() const { return code_ / 2; }
  constexpr bool negated() const { return code_ % 2 == 1; }

  // Node 0 is the constant true, node 1 + p is fact p, and every later node is a conjunction. An odd code is
  // the negation of its node, so negating never builds anything and a disjunction is a negated conjunction.
  std::uint32_t code_;
};

/// Formulas in negation normal form, stored once each. No operation recurses over a formula or visits a part twice.
class FormulaPool {
 public:
  enum class Kind { Constant, Literal, Conjunction, Disjunction };

  /// Results of substitute() by node, reusable for the same replacement.
  using Memo = std::unordered_map<std::uint32_t, Formula>;

  explicit FormulaPool(int facts);

  int facts() const { return static_cast<int>(atoms_) - 1; }

  Kind kind(Formula f) const;
  /// The literal that `f` is; its kind must be Literal.
  Literal literal(Formula f) const { return Literal::from_code(static_cast<int>(f.code_ - 2)); }
  /// The parts of a conjunction or disjunction in a fixed order; none for the other kinds.
  std::vector<Formula> parts(Formula f) const;
  /// The formulas whose conjunction `f` is: the parts of a conjunction, or else `f` alone.
  std::vector<Formula> conjuncts(Formula f) const;

  /// Nested conjunctions, constants, repeated and contradictory parts are simplified away.
  Formula conjunction(const std::vector<Formula>& parts);
  Formula disjunction(std::vector<Formula> parts);

  /// The same as `f`, but if it has many parts, conjunction() and disjunction() take it as one part, also after a
  /// substitution, instead of merging its parts with the others. So many formulas can contain it without a copy of its
  /// parts in each. It has the parts of `f`, but the two are not equal.
  Formula as_one_part(Formula f);

  /// Replaces every fact p by replacement(p).
  Formula substitute(Formula f, const std::function<Formula(int)>& replacement, Memo& memo) {
    return substitute(*this, f, replacement, memo);
  }
  /// The same for a formula of the pool `from`. The replacements and the result are formulas of this pool.
  Formula substitute(const FormulaPool& from, Formula f, const std::function<Formula(int)>& replacement, Memo& memo);
  /// Replaces the facts whose value is in `known` by that value.
  Formula simplify(Formula f, const LiteralSet& known, Memo& memo);
  Formula simplify(Formula f, const LiteralSet& known) {
    Memo memo;
    return simplify(f, known, memo);
  }

  /// The value of `f` where value(p) is the value of fact p, if it has one; three-valued.
  std::optional<bool> evaluate(Formula f, const std::function<std::optional<bool>(int)>& value) const;

  /// Adds literals of `known` that make `f` true to `proof`: all that a conjunction needs, and those of the first true
  /// part of a disjunction. False, and nothing added, if `known` does not make `f` true.
  bool prove(Formula f, const LiteralSet& known, LiteralSet& proof) const;

  /// The literals whose conjunction `f` is, or nothing if it is not one. Constant true has no literals.
  std::optional<std::vector<Literal>> as_literals(Formula f) const;
  /// The facts that occur in `f`, in ascending order.
  std::vector<int> facts_of(Formula f) const;

  /// Postfix notation: a non-negative token is a literal's code, the others are operators. The numbers after the last
  /// fact name the formulas that the tokens before this one completed, in their order, so that a part that occurs
  /// several times is written once.
  static constexpr int kNot = -1;
  static constexpr int conjunction_token(std::size_t operands) { return -narrow<int>(2 + 2 * operands); }
  static constexpr int disjunction_token(std::size_t operands) { return -narrow<int>(3 + 2 * operands); }
  /// Throws std::invalid_argument if the tokens are not one formula over the facts of the pool.
  Formula from_postfix(const std::vector<int>& tokens);
  /// Writes a conjunction or disjunction once, however often it or its negation occurs in `f`.
  std::vector<int> to_postfix(Formula f) const;

  /// The number of nodes. truncate() forgets the nodes added after the pool had `size` nodes, and with them
  /// every formula that was built since. It also repairs a pool in which building a formula ran out of memory.
  std::size_t size() const { return atoms_ + begin_.size() - 1; }
  void truncate(std::size_t size);
  /// Forgets the nodes after the first `size` that do not occur in the formulas of `used`, and with them every other
  /// formula that was built since. The remaining nodes move together, and the formulas of `used` are changed to match.
  void keep_only(std::size_t size, const std::vector<std::vector<Formula>*>& used);

 private:
  /// Whether `f` is the result of as_one_part(). Its node has a single part, the conjunction it stands for. Throws
  /// std::out_of_range if the pool has no such node.
  bool is_one_part(Formula f) const {
    return f.node() >= atoms_ && begin_.at(f.node() - atoms_ + 1) - begin_[f.node() - atoms_] == 1;
  }
  template <class Visit>
  void for_each_part(Formula f, Visit&& visit) const {
    if (f.node() < atoms_) return;
    const std::size_t k = (is_one_part(f) ? parts_[begin_[f.node() - atoms_]].node() : f.node()) - atoms_;
    for (std::uint32_t i = begin_[k]; i < begin_[k + 1]; ++i) visit(f.negated() ? ~parts_[i] : parts_[i]);
  }
  /// Calls visit(node) once for every node below and including that of `f`, parts first, except where skip(node).
  template <class Skip, class Visit>
  void post_order(Formula f, Skip&& skip, Visit&& visit) const;
  using Values = std::unordered_map<std::uint32_t, std::optional<bool>>;  // of the nodes that are no atoms
  /// The value of `f`, which is a literal or whose node is in `values`.
  std::optional<bool> value_of(Formula f, const std::function<std::optional<bool>(int)>& value,
                               const Values& values) const;
  /// The values of all nodes below and including that of `f`.
  Values values_below(Formula f, const std::function<std::optional<bool>(int)>& value) const;
  std::size_t hash_parts(const Formula* first, const Formula* last) const;
  /// The node with exactly these parts, which is added if there is none.
  Formula node_of(const std::vector<Formula>& parts);

  std::uint32_t atoms_;               // the constant and the facts
  std::vector<std::uint32_t> begin_;  // the parts of conjunction k are parts_[begin_[k]] .. parts_[begin_[k + 1] - 1]
  std::vector<Formula> parts_;
  std::unordered_multimap<std::size_t, std::uint32_t> nodes_by_hash_;
};

}  // namespace cpor
