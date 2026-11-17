#pragma once
#include <unordered_map>
#include <utility>
#include <vector>
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class RegressionEngine
 * @brief Regression: what must have held BEFORE an action for a formula to hold AFTER it.
 *
 * Used by BeliefState's regression-based checks (verify_condition_safely,
 * derive_learned_constraints). The planner's own history reasoning uses the
 * forward Z3 encoding instead (Z3BMCManager).
 */
class RegressionEngine {
public:
    /**
     * Regresses `current_rpn` through `action`, using `current_belief` (the
     * belief when the action ran) to decide which conditional effects fired.
     * Each fact token is replaced by:
     *  - TRUE / FALSE if an unconditional effect sets it;
     *  - the value of a conditional effect whose condition is known TRUE;
     *  - for conditional effects with UNKNOWN conditions c1..ck (assumed
     *    mutually exclusive): (OR of the ci setting it TRUE) OR
     *    (NOT (c1 OR ... OR ck) AND fact);
     *  - the fact itself otherwise (including non-deterministic effects).
     * Operators are copied unchanged.
     */
    static std::vector<int> regress_rpn(
        const std::vector<int>& current_rpn,
        const GroundedAction& action,
        const PartiallySpecifiedState& current_belief)
    {
        std::vector<int> regressed_rpn;
        regressed_rpn.reserve(current_rpn.size());

        // A token's substitution depends only on the token, so repeated tokens reuse it.
        std::unordered_map<int, std::vector<int>> token_substitution_cache;

        for (int token : current_rpn) {
            if (token < 0) {
                regressed_rpn.push_back(token);
                continue;
            }
            auto cached = token_substitution_cache.find(token);
            if (cached != token_substitution_cache.end()) {
                regressed_rpn.insert(regressed_rpn.end(), cached->second.begin(), cached->second.end());
                continue;
            }

            std::vector<int> substitute;
            bool modified_by_action = false;

            for (const auto& eff : action.guaranteed_effects) {
                if (eff.first == token) {
                    modified_by_action = true;
                    substitute.push_back(eff.second ? OP_TRUE : OP_FALSE);
                    break;
                }
            }

            if (!modified_by_action) {
                bool found_definite_true = false;
                bool definite_true_value = false;
                std::vector<std::pair<std::vector<int>, bool>> unresolved_ces;  // (condition, effect value)

                for (const auto& ce : action.conditional_effects) {
                    bool affects_token = false;
                    bool effect_value = false;
                    for (const auto& eff : ce.effects) {
                        if (eff.first == token) {
                            affects_token = true;
                            effect_value = eff.second;
                            break;
                        }
                    }
                    if (!affects_token) continue;

                    uint8_t cond_eval = Evaluator::evaluate_rpn_raw(ce.condition_rpn, current_belief);
                    if (cond_eval == VAL_TRUE) {
                        found_definite_true = true;
                        definite_true_value = effect_value;
                        break;
                    }
                    if (cond_eval == VAL_UNKNOWN) {
                        unresolved_ces.emplace_back(ce.condition_rpn, effect_value);
                    }
                }

                if (found_definite_true) {
                    modified_by_action = true;
                    substitute.push_back(definite_true_value ? OP_TRUE : OP_FALSE);
                } else if (!unresolved_ces.empty()) {
                    modified_by_action = true;
                    substitute = substitute_from_conditional_effects(unresolved_ces, token);
                }
            }

            if (!modified_by_action) {
                substitute.push_back(token);
            }

            regressed_rpn.insert(regressed_rpn.end(), substitute.begin(), substitute.end());
            token_substitution_cache.emplace(token, std::move(substitute));
        }
        return regressed_rpn;
    }

    /** NOT rpn; the negation of the empty (true) formula is FALSE. */
    static std::vector<int> negate_rpn(const std::vector<int>& rpn) {
        if (rpn.empty()) return {OP_FALSE};
        std::vector<int> negated;
        negated.reserve(rpn.size() + 1);
        negated.insert(negated.end(), rpn.begin(), rpn.end());
        negated.push_back(OP_NOT);
        return negated;
    }

private:
    /** {a, b, c} -> a b OR c OR; FALSE if empty. */
    static std::vector<int> or_chain(const std::vector<std::vector<int>>& parts) {
        if (parts.empty()) return {OP_FALSE};
        std::vector<int> result = parts[0];
        for (size_t i = 1; i < parts.size(); ++i) {
            result.insert(result.end(), parts[i].begin(), parts[i].end());
            result.push_back(OP_OR);
        }
        return result;
    }

    /** {a, b, c} -> a b AND c AND; TRUE if empty. */
    static std::vector<int> and_chain(const std::vector<std::vector<int>>& parts) {
        if (parts.empty()) return {OP_TRUE};
        std::vector<int> result = parts[0];
        for (size_t i = 1; i < parts.size(); ++i) {
            result.insert(result.end(), parts[i].begin(), parts[i].end());
            result.push_back(OP_AND);
        }
        return result;
    }

    /** The substitute for `token` when the conditions of all effects writing it are unknown. */
    static std::vector<int> substitute_from_conditional_effects(
        const std::vector<std::pair<std::vector<int>, bool>>& unresolved_ces,
        int token)
    {
        std::vector<std::vector<int>> all_conditions;
        std::vector<std::vector<int>> true_conditions;
        all_conditions.reserve(unresolved_ces.size());
        for (const auto& [condition_rpn, effect_value] : unresolved_ces) {
            all_conditions.push_back(condition_rpn);
            if (effect_value) true_conditions.push_back(condition_rpn);
        }

        std::vector<int> unchanged = and_chain({negate_rpn(or_chain(all_conditions)), {token}});
        if (true_conditions.empty()) {
            return unchanged;
        }
        return or_chain({or_chain(true_conditions), unchanged});
    }
};

} // namespace CPOR
