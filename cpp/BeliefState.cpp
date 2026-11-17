#include "BeliefState.hpp"
#include "Evaluator.hpp"
#include "Regression.hpp"
#include "Z3BMCManager.hpp"
#include "Z3Manager.hpp"

namespace CPOR {

namespace {

/**
 * Encodes the history in Z3, one time step per action: step 0 holds the
 * initial belief and every initial constraint; step i+1 holds the transition
 * of action i and the facts known in the belief after it. A model is an
 * initial world together with its progression, so it agrees with the whole
 * history by construction. Size: linear in the history length.
 */
void encode_history(Z3BMCManager& encoding, const PartiallySpecifiedState& initial_state,
                    const std::vector<int>& action_history, const std::vector<PartiallySpecifiedState>& state_history,
                    const PartiallySpecifiedState& current_state, const ProblemDef& problem) {
    encoding.build_root(0, initial_state, problem);
    for (size_t i = 0; i < action_history.size(); ++i) {
        const PartiallySpecifiedState& after = (i + 1 < state_history.size()) ? state_history[i + 1] : current_state;
        encoding.build_child(static_cast<int>(i) + 1, static_cast<int>(i),
                             problem.actions[action_history[i]], after, problem, &state_history[i]);
    }
}

} // namespace

void BeliefState::apply_forward_action(int action_id, const PartiallySpecifiedState& next_state) {
    state_history.push_back(current_state);
    action_history.push_back(action_id);
    current_state = next_state;
}

std::vector<PartiallySpecifiedState> BeliefState::sample_current_worlds(const ProblemDef& global_problem, int k,
                                                                        const std::vector<int>* extra_rpn) const {
    if (k <= 0) return {};
    Z3BMCManager encoding(global_problem.total_predicates);
    encode_history(encoding, initial_state, action_history, state_history, current_state, global_problem);
    return encoding.sample_at(static_cast<int>(action_history.size()), current_state, k, extra_rpn);
}

bool BeliefState::is_entailed_by_history(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const {
    if (rpn_condition.empty()) return true;
    if (Evaluator::evaluate(rpn_condition, current_state, EvalMode::PESSIMISTIC)) return true;
    Z3BMCManager encoding(global_problem.total_predicates);
    encode_history(encoding, initial_state, action_history, state_history, current_state, global_problem);
    // Entailed iff the negation can't hold at the last step.
    return encoding.rpn_impossible_at(static_cast<int>(action_history.size()), RegressionEngine::negate_rpn(rpn_condition));
}

bool BeliefState::verify_condition_safely(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const {
    if (rpn_condition.empty()) return true;
    std::vector<int> regressed = regress_to_root(rpn_condition, global_problem);
    if (regressed.empty()) return true;
    if (Evaluator::evaluate(regressed, initial_state, EvalMode::PESSIMISTIC)) return true;
    return g_z3_entailment_manager.formula_is_entailed(regressed, initial_state, global_problem,
                                                       derive_learned_constraints(global_problem));
}

std::vector<int> BeliefState::regress_to_root(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const {
    std::vector<int> current_rpn = rpn_condition;
    for (int i = static_cast<int>(action_history.size()) - 1; i >= 0; --i) {
        current_rpn = RegressionEngine::regress_rpn(current_rpn, global_problem.actions[action_history[i]], state_history[i]);
    }
    return current_rpn;
}

std::vector<std::vector<int>> BeliefState::derive_learned_constraints(const ProblemDef& global_problem) const {
    std::vector<std::vector<int>> constraints;
    for (size_t i = 0; i < action_history.size(); ++i) {
        const PartiallySpecifiedState& before = state_history[i];
        const PartiallySpecifiedState& after = (i + 1 < state_history.size()) ? state_history[i + 1] : current_state;

        for (int fact_id = 0; fact_id < global_problem.total_predicates; ++fact_id) {
            if (!before.is_unknown(fact_id) || after.is_unknown(fact_id)) continue;

            // The fact became known right after step i: regress that through
            // steps i..0, including step i itself, since step i's own action
            // may be what set it.
            std::vector<int> learned_rpn = after.is_true(fact_id)
                ? std::vector<int>{fact_id}
                : RegressionEngine::negate_rpn({fact_id});
            for (int j = static_cast<int>(i); j >= 0; --j) {
                learned_rpn = RegressionEngine::regress_rpn(learned_rpn, global_problem.actions[action_history[j]], state_history[j]);
            }
            constraints.push_back(std::move(learned_rpn));
        }
    }
    return constraints;
}

} // namespace CPOR
