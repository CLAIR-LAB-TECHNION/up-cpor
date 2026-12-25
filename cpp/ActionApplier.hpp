#pragma once
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

/**
 * @file ActionApplier.hpp
 * @brief Applies an action to a belief.
 *
 * All effect conditions are evaluated on the belief BEFORE the action (PDDL
 * semantics), then the effects are written in this order: unconditional
 * effects, numeric effects, conditional effects (overriding earlier writes),
 * non-deterministic effects.
 *
 * A conditional effect whose condition is UNKNOWN may or may not happen, so
 * the facts it writes become UNKNOWN ("knowledge loss"). When the condition is
 * a plain conjunction of literals, a provenance entry is recorded so that a
 * later observation of the fact can tell which way the condition went
 * (PartiallySpecifiedState::apply_provenance_deductions).
 */
class ActionApplier {
public:
    /** Applies `action` to `state` in place. Does not check the precondition. */
    static void apply_action(const GroundedAction& action, PartiallySpecifiedState& state) {
        // Conditions read the state before the action; copy it only when there are conditions.
        std::unique_ptr<const PartiallySpecifiedState> pre_state_storage;
        const PartiallySpecifiedState* pre_state = &state;
        if (!action.conditional_effects.empty()) {
            pre_state_storage = std::make_unique<const PartiallySpecifiedState>(state);
            pre_state = pre_state_storage.get();
        }

        // Initial-state constraints the unconditional effects may falsify.
        for (int c : action.breaks_constraints) state.mark_constraint_broken(c);

        // Provenance whose condition mentions a fact this action may change
        // describes an older value of that fact: drop it.
        if (!state.pending_provenance.empty()) {
            for (const auto& eff : action.guaranteed_effects) state.drop_provenance_mentioning(eff.first);
            for (int nd_fact : action.non_deterministic_effects) state.drop_provenance_mentioning(nd_fact);
            for (const auto& ce : action.conditional_effects) {
                if (Evaluator::evaluate_rpn_raw(ce.condition_rpn, *pre_state) == VAL_FALSE) continue;
                for (const auto& eff : ce.effects) state.drop_provenance_mentioning(eff.first);
            }
        }

        // 1. Unconditional effects.
        for (const auto& eff : action.guaranteed_effects) {
            state.clear_provenance(eff.first);
            state.set_known_value(eff.first, eff.second);
        }

        // 2. Numeric effects.
        for (const auto& num_eff : action.numeric_effects) {
            state.apply_numeric_effect(num_eff);
        }

        // 3. Conditional effects.
        // If two conditional effects of this action make the same fact
        // unknown, a later observation of it can't be attributed to either
        // condition, so its provenance is discarded (`degraded_facts`).
        std::unordered_set<int> degraded_facts;
        for (const auto& ce : action.conditional_effects) {
            uint8_t cond_result = Evaluator::evaluate_rpn_raw(ce.condition_rpn, *pre_state);

            // An effect that fired, or may have fired, may have falsified these constraints.
            if (cond_result != VAL_FALSE) {
                for (int c : ce.breaks_constraints) state.mark_constraint_broken(c);
            }

            if (cond_result == VAL_TRUE) {
                for (const auto& eff : ce.effects) {
                    state.clear_provenance(eff.first);
                    state.set_known_value(eff.first, eff.second);
                }
            }
            else if (cond_result == VAL_UNKNOWN) {
                // The condition literals that were still unknown. None are
                // recorded if one of them is a fact this action may change:
                // the deduction would assign its old value to the new belief.
                auto extracted = flat_conjunction(ce.condition_rpn);
                std::vector<std::pair<int, bool>> unknown_literals;
                if (extracted.first) {
                    for (const auto& lit : extracted.second) {
                        if (pre_state->is_unknown(lit.first)) unknown_literals.push_back(lit);
                    }
                    for (const auto& lit : unknown_literals) {
                        if (action.may_write(lit.first)) { unknown_literals.clear(); break; }
                    }
                }
                for (const auto& eff : ce.effects) {
                    bool degraded_before = !degraded_facts.insert(eff.first).second;
                    state.set_unknown(eff.first);
                    if (degraded_before) {
                        state.clear_provenance(eff.first);
                    } else if (!unknown_literals.empty() && !pre_state->is_unknown(eff.first) &&
                               pre_state->is_true(eff.first) != eff.second) {  // only a real change is evidence
                        state.record_conditional_provenance(eff.first, unknown_literals, eff.second);
                    }
                }
            }
        }

        // 4. Non-deterministic effects.
        for (int nd_fact : action.non_deterministic_effects) {
            state.set_unknown(nd_fact);
        }
    }
};
