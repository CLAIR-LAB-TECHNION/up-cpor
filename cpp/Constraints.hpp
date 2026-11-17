#pragma once
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

/**
 * @file Constraints.hpp
 * @brief Using the initial-state constraints (oneofs and or-clauses) soundly in later beliefs.
 *
 * A constraint describes the INITIAL state. It may be used to deduce facts in
 * a later belief only while no action that could falsify it has (possibly)
 * run. Examples:
 *  - localize's oneof over at(...) survives every move: a move deletes the
 *    position its condition requires and adds exactly one other position;
 *  - unix's oneof over file-in-dir(f, d) breaks on `mv f d root`: root is
 *    outside the group, so afterwards every member is false;
 *  - blocksworld's (oneof (clear b3) (clear b2)) breaks when a block is put on b3.
 *
 * analyze_constraints() records which constraints each effect block may break;
 * ActionApplier marks them broken in the belief when the block (possibly)
 * fires; apply_constraint_deductions() uses only the unbroken ones.
 */
namespace CPOR {

inline int num_constraints(const ProblemDef& problem) {
    return static_cast<int>(problem.oneofs.size() + problem.or_clauses.size());
}

namespace detail {

/** One group of effects that fire together: the unconditional effects, or one conditional effect. */
struct EffectBlock {
    std::unordered_map<int, bool> writes;     ///< final value written per fact (last write wins)
    std::unordered_set<int> nondet;           ///< facts made unknown
    std::unordered_set<int> required_true;    ///< facts the block's condition requires true
    std::unordered_set<int> required_false;   ///< facts the block's condition requires false
    bool condition_known{true};               ///< the condition is a plain conjunction of literals
    std::vector<int>* breaks{nullptr};        ///< where to record the constraint ids it breaks
};

/** Does `block` keep "exactly one member of `group` is true"? */
inline bool preserves_oneof(const EffectBlock& block, const std::vector<int>& group) {
    bool touched = false;
    std::vector<int> adds, dels;
    for (int m : group) {
        if (block.nondet.count(m)) return false;
        auto it = block.writes.find(m);
        if (it == block.writes.end()) continue;
        touched = true;
        (it->second ? adds : dels).push_back(m);
    }
    if (!touched) return true;
    if (!block.condition_known) return false;
    // A "move": the condition guarantees member d is the true one; the block
    // deletes d and adds exactly one other member.
    if (adds.size() == 1 && dels.size() == 1 && adds[0] != dels[0]) {
        return block.required_true.count(dels[0]) > 0;
    }
    // Re-adding the member the condition already guarantees true.
    if (adds.size() == 1 && dels.empty()) {
        return block.required_true.count(adds[0]) > 0;
    }
    // Deleting members the condition guarantees false.
    if (adds.empty() && !dels.empty()) {
        for (int d : dels) if (!block.required_false.count(d)) return false;
        return true;
    }
    return false;
}

/** Does `block` keep "at least one literal of `clause` holds"? */
inline bool preserves_clause(const EffectBlock& block, const std::vector<std::pair<int, bool>>& clause) {
    bool falsifies = false;
    for (const auto& lit : clause) {
        if (block.nondet.count(lit.first)) { falsifies = true; continue; }
        auto it = block.writes.find(lit.first);
        if (it == block.writes.end()) continue;
        if (it->second == lit.second) return true;  // the block makes the clause true
        // Writing a value the condition already guarantees changes nothing.
        bool unchanged = block.condition_known &&
            (it->second ? block.required_true.count(lit.first) > 0 : block.required_false.count(lit.first) > 0);
        if (!unchanged) falsifies = true;
    }
    return !falsifies;
}

} // namespace detail

/**
 * Fills GroundedAction::breaks_constraints and ConditionalEffect::breaks_constraints
 * for every action, and sets problem.constraints_analyzed. Idempotent.
 */
inline void analyze_constraints(ProblemDef& problem) {
    const int n_oneof = static_cast<int>(problem.oneofs.size());

    for (auto& action : problem.actions) {
        action.breaks_constraints.clear();
        for (auto& ce : action.conditional_effects) ce.breaks_constraints.clear();

        auto pre = flat_conjunction(action.precondition_rpn);

        // Block 0: unconditional effects (condition = the precondition).
        // Then one block per conditional effect (condition = precondition AND its condition).
        std::vector<detail::EffectBlock> blocks;
        {
            detail::EffectBlock b;
            for (const auto& e : action.guaranteed_effects) b.writes[e.first] = e.second;
            for (int f : action.non_deterministic_effects) b.nondet.insert(f);
            b.condition_known = pre.first;
            for (const auto& lit : pre.second) (lit.second ? b.required_true : b.required_false).insert(lit.first);
            b.breaks = &action.breaks_constraints;
            blocks.push_back(std::move(b));
        }
        for (auto& ce : action.conditional_effects) {
            detail::EffectBlock b;
            for (const auto& e : ce.effects) b.writes[e.first] = e.second;
            auto cond = flat_conjunction(ce.condition_rpn);
            b.condition_known = pre.first && cond.first;
            for (const auto& lit : pre.second) (lit.second ? b.required_true : b.required_false).insert(lit.first);
            for (const auto& lit : cond.second) (lit.second ? b.required_true : b.required_false).insert(lit.first);
            b.breaks = &ce.breaks_constraints;
            blocks.push_back(std::move(b));
        }

        for (int g = 0; g < n_oneof; ++g) {
            const auto& group = problem.oneofs[g];
            std::vector<size_t> touching;
            for (size_t bi = 0; bi < blocks.size(); ++bi) {
                for (int m : group) {
                    if (blocks[bi].writes.count(m) || blocks[bi].nondet.count(m)) { touching.push_back(bi); break; }
                }
            }
            if (touching.empty()) continue;

            bool all_preserve = true;
            for (size_t bi : touching) {
                if (!detail::preserves_oneof(blocks[bi], group)) { all_preserve = false; break; }
            }
            // Several blocks touching one group are safe only if at most one
            // can fire: each conditional on a DIFFERENT member being the true one.
            if (all_preserve && touching.size() > 1) {
                std::unordered_set<int> seen;
                for (size_t bi : touching) {
                    if (bi == 0) { all_preserve = false; break; }  // the unconditional block always fires
                    int key = -1;
                    for (int m : group) if (blocks[bi].required_true.count(m)) { key = m; break; }
                    if (key == -1 || !seen.insert(key).second) { all_preserve = false; break; }
                }
            }
            if (!all_preserve) {
                for (size_t bi : touching) blocks[bi].breaks->push_back(g);
            }
        }

        for (size_t c = 0; c < problem.or_clauses.size(); ++c) {
            for (auto& b : blocks) {
                if (!detail::preserves_clause(b, problem.or_clauses[c])) b.breaks->push_back(n_oneof + static_cast<int>(c));
            }
        }
    }
    problem.constraints_analyzed = true;
}

/**
 * Unit propagation of every unbroken constraint over `state`, to a fixpoint:
 *  - oneof: one member true -> the others false; all false but one -> it true;
 *  - or-clause: all literals false but one -> that literal holds.
 * Returns false if an unbroken constraint is violated (the belief is impossible).
 * Unanalyzed problems treat every oneof as unbroken and ignore or-clauses.
 */
inline bool apply_constraint_deductions(PartiallySpecifiedState& state, const ProblemDef& problem) {
    const bool analyzed = problem.constraints_analyzed;
    const int n_oneof = static_cast<int>(problem.oneofs.size());
    bool consistent = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (int g = 0; g < n_oneof; ++g) {
            if (analyzed && state.is_constraint_broken(g)) continue;
            const auto& group = problem.oneofs[g];
            int true_count = 0, unknown_count = 0, last_unknown = -1;
            for (int id : group) {
                if (state.is_true(id)) true_count++;
                else if (state.is_unknown(id)) { unknown_count++; last_unknown = id; }
            }
            if (true_count > 1) { consistent = false; continue; }
            if (true_count == 0 && unknown_count == 0) { consistent = false; continue; }
            if (true_count == 1 && unknown_count > 0) {
                for (int id : group) if (state.is_unknown(id)) { state.set_known_value(id, false); changed = true; }
            } else if (true_count == 0 && unknown_count == 1) {
                state.set_known_value(last_unknown, true);
                changed = true;
            }
        }
        if (!analyzed) continue;
        for (size_t c = 0; c < problem.or_clauses.size(); ++c) {
            if (state.is_constraint_broken(n_oneof + static_cast<int>(c))) continue;
            bool satisfied = false;
            int unknown_count = 0;
            std::pair<int, bool> last{-1, false};
            for (const auto& lit : problem.or_clauses[c]) {
                if (state.is_unknown(lit.first)) { unknown_count++; last = lit; continue; }
                if (state.is_true(lit.first) == lit.second) { satisfied = true; break; }
            }
            if (satisfied) continue;
            if (unknown_count == 0) { consistent = false; continue; }
            if (unknown_count == 1) {
                state.set_known_value(last.first, last.second);
                changed = true;
            }
        }
    }
    return consistent;
}

} // namespace CPOR
