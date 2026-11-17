#include "FFBridge.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include "Evaluator.hpp"

// FF-v2.3/ff_api.h
extern "C" {
    int ff_load_problem(
        int num_facts,
        int num_ops,
        int num_effects,
        const int* effect_op,
        const int* effect_pc_flat, const int* effect_pc_offsets, const int* effect_pc_counts,
        const int* effect_add_flat, const int* effect_add_offsets, const int* effect_add_counts,
        const int* effect_del_flat, const int* effect_del_offsets, const int* effect_del_counts,
        int num_goal_facts, const int* goal_facts
    );
    int* ff_search(const uint64_t* determinized_state_bitset, int* out_plan_length);
    void ff_reset_search_state();
    void ff_clear_hash_table();
}

namespace CPOR {

bool FFBridge::s_available = false;
bool FFBridge::s_original_loaded = false;
const ProblemDef* FFBridge::s_original = nullptr;
int FFBridge::s_total_predicates = 0;
std::vector<int> FFBridge::s_shadow_fact_of;
int FFBridge::s_num_ff_facts = 0;

namespace {

/** (fact id, required value). */
using Literal = std::pair<int, bool>;

enum class RpnKind { Unrepresentable, Constant, Conjunction };

/** A formula classified for FF: a constant, a conjunction of literals, or neither. */
struct RpnResult {
    RpnKind kind;
    bool const_value = false;
    std::vector<Literal> literals;  ///< deduplicated, for kind == Conjunction

    static RpnResult unrepresentable() { return RpnResult{RpnKind::Unrepresentable, false, {}}; }
    static RpnResult constant(bool v) { return RpnResult{RpnKind::Constant, v, {}}; }
    static RpnResult conjunction(std::vector<Literal> lits) {
        return RpnResult{RpnKind::Conjunction, false, std::move(lits)};
    }
};

void add_literal(std::vector<Literal>& lits, Literal lit) {
    for (const auto& existing : lits) {
        if (existing == lit) return;
    }
    lits.push_back(lit);
}

/** AND; an unrepresentable conjunct is dropped (relaxed to true). */
RpnResult combine_and(const RpnResult& a, const RpnResult& b) {
    if (a.kind == RpnKind::Unrepresentable) return b;
    if (b.kind == RpnKind::Unrepresentable) return a;
    if (a.kind == RpnKind::Constant && !a.const_value) return RpnResult::constant(false);
    if (b.kind == RpnKind::Constant && !b.const_value) return RpnResult::constant(false);
    if (a.kind == RpnKind::Constant && a.const_value) return b;
    if (b.kind == RpnKind::Constant && b.const_value) return a;
    std::vector<Literal> merged = a.literals;
    for (const auto& lit : b.literals) add_literal(merged, lit);
    return RpnResult::conjunction(std::move(merged));
}

/** OR is representable only when one side is a constant. */
RpnResult combine_or(const RpnResult& a, const RpnResult& b) {
    if (a.kind == RpnKind::Constant && a.const_value) return RpnResult::constant(true);
    if (b.kind == RpnKind::Constant && b.const_value) return RpnResult::constant(true);
    if (a.kind == RpnKind::Constant && !a.const_value) return b;
    if (b.kind == RpnKind::Constant && !b.const_value) return a;
    return RpnResult::unrepresentable();
}

/** NOT is representable for a constant or a single literal. */
RpnResult combine_not(const RpnResult& a) {
    if (a.kind == RpnKind::Unrepresentable) return RpnResult::unrepresentable();
    if (a.kind == RpnKind::Constant) return RpnResult::constant(!a.const_value);
    if (a.literals.size() == 1) {
        return RpnResult::conjunction({{a.literals[0].first, !a.literals[0].second}});
    }
    return RpnResult::unrepresentable();
}

/** a = b is representable only when one side is a constant. */
RpnResult combine_equals(const RpnResult& a, const RpnResult& b) {
    if (a.kind == RpnKind::Constant) return a.const_value ? b : combine_not(b);
    if (b.kind == RpnKind::Constant) return b.const_value ? a : combine_not(a);
    return RpnResult::unrepresentable();
}

/** Classifies an RPN formula, evaluating it symbolically on a stack like the Evaluator does. */
RpnResult evaluate_rpn_symbolic(const std::vector<int>& rpn) {
    if (rpn.empty()) return RpnResult::constant(true);

    std::vector<RpnResult> stack;
    stack.reserve(rpn.size());
    for (int token : rpn) {
        if (token >= 0) {
            stack.push_back(RpnResult::conjunction({{token, true}}));
        } else if (token == OP_TRUE) {
            stack.push_back(RpnResult::constant(true));
        } else if (token == OP_FALSE) {
            stack.push_back(RpnResult::constant(false));
        } else if (token == OP_NOT) {
            if (stack.empty()) return RpnResult::unrepresentable();
            RpnResult a = std::move(stack.back());
            stack.pop_back();
            stack.push_back(combine_not(a));
        } else {
            if (stack.size() < 2) return RpnResult::unrepresentable();
            RpnResult right = std::move(stack.back());
            stack.pop_back();
            RpnResult left = std::move(stack.back());
            stack.pop_back();
            if (token == OP_AND) stack.push_back(combine_and(left, right));
            else if (token == OP_OR) stack.push_back(combine_or(left, right));
            else if (token == OP_EQUALS) stack.push_back(combine_equals(left, right));
            else return RpnResult::unrepresentable();
        }
    }
    if (stack.size() != 1) return RpnResult::unrepresentable();
    return stack.back();
}

/** One FF effect: its own condition (the operator precondition is added when lowering) and its writes. */
struct AnalyzedEffect {
    std::vector<Literal> condition;
    std::vector<Literal> effects;  ///< (fact id, new value)
};

struct AnalyzedOperator {
    std::vector<Literal> precondition;
    std::vector<AnalyzedEffect> effects;
};

} // namespace

bool FFBridge::build(const ProblemDef& problem) {
    s_original = &problem;
    s_available = load_into_ff(problem);
    s_original_loaded = true;
    return s_available;
}

bool FFBridge::is_available() {
    return s_available;
}

bool FFBridge::ensure_original_loaded() {
    if (!s_available || s_original == nullptr) return false;
    if (!s_original_loaded) {
        load_into_ff(*s_original);
        s_original_loaded = true;
    }
    return true;
}

std::vector<int> FFBridge::search(const PartiallySpecifiedState& concrete_state) {
    if (!ensure_original_loaded()) return {};
    ff_reset_search_state();
    std::vector<uint64_t> extended = build_extended_bitset(concrete_state);
    int plan_length = 0;
    int* raw_plan = ff_search(extended.data(), &plan_length);
    if (raw_plan == nullptr || plan_length < 0) return {};
    std::vector<int> plan(raw_plan, raw_plan + plan_length);
    std::free(raw_plan);
    return plan;
}

std::vector<int> FFBridge::search_problem(const ProblemDef& problem, const PartiallySpecifiedState& initial) {
    s_original_loaded = false;
    if (!load_into_ff(problem)) return {};
    ff_reset_search_state();
    std::vector<uint64_t> extended = build_extended_bitset(initial);
    int plan_length = 0;
    int* raw_plan = ff_search(extended.data(), &plan_length);
    if (raw_plan == nullptr || plan_length < 0) return {};
    std::vector<int> plan(raw_plan, raw_plan + plan_length);
    std::free(raw_plan);
    return plan;
}

bool FFBridge::load_into_ff(const ProblemDef& problem) {
    s_total_predicates = problem.total_predicates;
    s_shadow_fact_of.assign(problem.total_predicates, -1);
    s_num_ff_facts = 0;

    // Pass 1: classify every formula.
    RpnResult goal_result = evaluate_rpn_symbolic(problem.goal_rpn);
    if (goal_result.kind == RpnKind::Unrepresentable) return false;
    if (goal_result.kind == RpnKind::Constant && !goal_result.const_value) return false;

    std::vector<AnalyzedOperator> ops;
    ops.reserve(problem.actions.size());
    for (const auto& action : problem.actions) {
        RpnResult pre = evaluate_rpn_symbolic(action.precondition_rpn);

        // One operator per action, so FF's operator index is the action id.
        AnalyzedOperator op;
        if (pre.kind == RpnKind::Conjunction) {
            op.precondition = pre.literals;
        } else if (pre.kind == RpnKind::Constant && !pre.const_value) {
            ops.push_back(std::move(op));  // never applicable: no effects
            continue;
        }
        // Constant true or unrepresentable: empty precondition (always applicable).

        // The unconditional effect is always registered, even when empty, so
        // FF knows the operator is applicable.
        AnalyzedEffect unconditional;
        for (const auto& eff : action.guaranteed_effects) unconditional.effects.emplace_back(eff.first, eff.second);
        for (int nd_fact : action.non_deterministic_effects) unconditional.effects.emplace_back(nd_fact, true);
        op.effects.push_back(std::move(unconditional));

        for (const auto& ce : action.conditional_effects) {
            RpnResult cond = evaluate_rpn_symbolic(ce.condition_rpn);
            if (cond.kind == RpnKind::Unrepresentable) continue;
            if (cond.kind == RpnKind::Constant && !cond.const_value) continue;
            AnalyzedEffect ae;
            if (cond.kind == RpnKind::Conjunction) ae.condition = cond.literals;
            for (const auto& eff : ce.effects) ae.effects.emplace_back(eff.first, eff.second);
            op.effects.push_back(std::move(ae));
        }
        ops.push_back(std::move(op));
    }

    // Pass 2: a shadow fact for every fact used negatively somewhere.
    auto scan_for_negatives = [&](const std::vector<Literal>& lits) {
        for (const auto& lit : lits) {
            if (!lit.second && s_shadow_fact_of[lit.first] == -1) s_shadow_fact_of[lit.first] = 0;
        }
    };
    if (goal_result.kind == RpnKind::Conjunction) scan_for_negatives(goal_result.literals);
    for (const auto& op : ops) {
        scan_for_negatives(op.precondition);
        for (const auto& eff : op.effects) scan_for_negatives(eff.condition);
    }
    int next_fact_id = problem.total_predicates;
    for (int i = 0; i < problem.total_predicates; ++i) {
        if (s_shadow_fact_of[i] == 0) s_shadow_fact_of[i] = next_fact_id++;
    }
    s_num_ff_facts = next_fact_id;

    // Pass 3: flatten into FF's arrays.
    auto literal_to_ff_fact = [&](const Literal& lit) -> int {
        return lit.second ? lit.first : s_shadow_fact_of[lit.first];
    };

    std::vector<int> effect_op;
    std::vector<int> effect_pc_flat, effect_pc_offsets, effect_pc_counts;
    std::vector<int> effect_add_flat, effect_add_offsets, effect_add_counts;
    std::vector<int> effect_del_flat, effect_del_offsets, effect_del_counts;

    for (size_t op_idx = 0; op_idx < ops.size(); ++op_idx) {
        const AnalyzedOperator& op = ops[op_idx];
        for (const auto& eff : op.effects) {
            effect_op.push_back(static_cast<int>(op_idx));

            // Precondition of an FF effect = operator precondition + the effect's condition.
            std::vector<int> pc_facts;
            pc_facts.reserve(op.precondition.size() + eff.condition.size());
            for (const auto& lit : op.precondition) pc_facts.push_back(literal_to_ff_fact(lit));
            for (const auto& lit : eff.condition) pc_facts.push_back(literal_to_ff_fact(lit));
            std::sort(pc_facts.begin(), pc_facts.end());
            pc_facts.erase(std::unique(pc_facts.begin(), pc_facts.end()), pc_facts.end());
            effect_pc_offsets.push_back(static_cast<int>(effect_pc_flat.size()));
            effect_pc_counts.push_back(static_cast<int>(pc_facts.size()));
            effect_pc_flat.insert(effect_pc_flat.end(), pc_facts.begin(), pc_facts.end());

            // Adding P deletes not-P and vice versa.
            std::vector<int> add_facts, del_facts;
            for (const auto& fx : eff.effects) {
                int fact = fx.first;
                int shadow = s_shadow_fact_of[fact];
                if (fx.second) {
                    add_facts.push_back(fact);
                    if (shadow != -1) del_facts.push_back(shadow);
                } else {
                    del_facts.push_back(fact);
                    if (shadow != -1) add_facts.push_back(shadow);
                }
            }
            effect_add_offsets.push_back(static_cast<int>(effect_add_flat.size()));
            effect_add_counts.push_back(static_cast<int>(add_facts.size()));
            effect_add_flat.insert(effect_add_flat.end(), add_facts.begin(), add_facts.end());
            effect_del_offsets.push_back(static_cast<int>(effect_del_flat.size()));
            effect_del_counts.push_back(static_cast<int>(del_facts.size()));
            effect_del_flat.insert(effect_del_flat.end(), del_facts.begin(), del_facts.end());
        }
    }

    std::vector<int> goal_facts;
    if (goal_result.kind == RpnKind::Conjunction) {
        for (const auto& lit : goal_result.literals) goal_facts.push_back(literal_to_ff_fact(lit));
    }

    auto data_or_null = [](const std::vector<int>& v) { return v.empty() ? nullptr : v.data(); };
    int ok = ff_load_problem(
        s_num_ff_facts,
        static_cast<int>(ops.size()),
        static_cast<int>(effect_op.size()),
        data_or_null(effect_op),
        data_or_null(effect_pc_flat), data_or_null(effect_pc_offsets), data_or_null(effect_pc_counts),
        data_or_null(effect_add_flat), data_or_null(effect_add_offsets), data_or_null(effect_add_counts),
        data_or_null(effect_del_flat), data_or_null(effect_del_offsets), data_or_null(effect_del_counts),
        static_cast<int>(goal_facts.size()), data_or_null(goal_facts)
    );

    // FF's state hash table is keyed by fact numbering, so it must not survive a problem change.
    ff_clear_hash_table();
    return ok != 0;
}

std::vector<uint64_t> FFBridge::build_extended_bitset(const PartiallySpecifiedState& concrete_state) {
    std::vector<uint64_t> extended((static_cast<size_t>(s_num_ff_facts) / 64) + 1, 0ULL);
    for (int i = 0; i < s_total_predicates; ++i) {
        if (concrete_state.is_true(i)) {
            extended[i / 64] |= (1ULL << (i % 64));
        } else if (s_shadow_fact_of[i] != -1) {
            int shadow = s_shadow_fact_of[i];
            extended[shadow / 64] |= (1ULL << (shadow % 64));
        }
    }
    return extended;
}

} // namespace CPOR
