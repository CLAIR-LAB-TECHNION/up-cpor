#pragma once
#include <cstdint>
#include <vector>
#include "ProblemData.hpp"
#include "State.hpp"

namespace CPOR {

/**
 * @class BeliefState
 * @brief A belief together with its history: the initial belief, every action
 * taken, and the belief before each of them.
 *
 * The flat belief (PartiallySpecifiedState) only records facts that hold in
 * every possible world. Questions it cannot answer are answered from the
 * history: a world is possible iff it starts in a state allowed by the initial
 * belief and constraints, and, progressed through the actions, agrees with
 * every belief recorded along the way (observations included).
 */
class BeliefState {
private:
    PartiallySpecifiedState initial_state;
    PartiallySpecifiedState current_state;
    std::vector<int> action_history;
    std::vector<PartiallySpecifiedState> state_history;  ///< state_history[i]: belief before action_history[i]

public:
    BeliefState() = default;

    explicit BeliefState(const PartiallySpecifiedState& init_state)
        : initial_state(init_state), current_state(init_state) {}

    const PartiallySpecifiedState& get_current_state() const { return current_state; }
    const std::vector<int>& get_action_history() const { return action_history; }

    /** Records that `action_id` was applied and the belief is now `next_state`. */
    void apply_forward_action(int action_id, const PartiallySpecifiedState& next_state);

    /**
     * Up to `k` distinct fully known current worlds consistent with the whole
     * history (and, if given, satisfying `extra_rpn` now). Empty if no world is
     * consistent with the history. Encodes the history step by step in Z3 (Z3BMCManager).
     */
    std::vector<PartiallySpecifiedState> sample_current_worlds(const ProblemDef& global_problem, int k,
                                                               const std::vector<int>* extra_rpn = nullptr) const;

    /** Whether `rpn_condition` holds in every world consistent with the whole history. */
    bool is_entailed_by_history(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const;

    /**
     * The same question answered by regression: the condition is regressed
     * to the initial state and checked against the initial belief plus
     * everything the history's observations imply about the initial state
     * (derive_learned_constraints), with Z3.
     */
    bool verify_condition_safely(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const;

private:
    /** `rpn_condition` regressed through the whole action history, as a formula about the initial state. */
    std::vector<int> regress_to_root(const std::vector<int>& rpn_condition, const ProblemDef& global_problem) const;

    /**
     * For every fact that became known at some step, that fact regressed
     * back to a formula about the initial state: what the history taught.
     */
    std::vector<std::vector<int>> derive_learned_constraints(const ProblemDef& global_problem) const;
};

} // namespace CPOR
