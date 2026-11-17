#pragma once
#include <unordered_map>
#include <vector>
#include "BeliefState.hpp"
#include "ProblemData.hpp"

namespace CPOR {

/**
 * @class SDRPlanner
 * @brief The SDR algorithm (Brafman & Shani, JAIR 2012).
 *
 * Planning step: sample a few worlds consistent with the history, assume one
 * of them is real (world 0), and run FF on the knowledge translation
 * (KnowledgeTranslation.hpp) so the plan includes the sensing needed to make
 * preconditions and the goal known.
 *
 * Used in two ways:
 *  - an online session (an object): get_next_action() / apply_observation(),
 *    backing up_cpor.engine.SDRImpl;
 *  - static planning calls used by the CPOR loop (CPORSolver::solve_cpor_loop):
 *    compute_linear_plan() and plan_identifying().
 */
class SDRPlanner {
public:
    SDRPlanner(const PartiallySpecifiedState& initial_state, const ProblemDef& problem);

    /**
     * CPOR's OnlinePlan step: a plan from `current_belief`, truncated before
     * the first action whose precondition fails, or that leads into a known
     * dead end, in one of the sampled worlds. After a sensing action the plan
     * continues along world 0's outcome.
     *
     * @param sample_size               worlds sampled from the history
     * @param out_blocking_action_id    the action the plan was truncated at, or -1
     * @param out_blocking_fact_tokens  when no plan was found: the unknown goal
     *                                  facts, or else every unknown fact
     * @param inout_has_guide_witness, inout_guide_witness
     *        world 0. Used as world 0 if it still agrees with the belief; on
     *        return, the world 0 the plan was made for, as it was BEFORE the
     *        plan (the caller advances it with the actions it executes).
     * @param out_belief_impossible     set when no world is consistent with the history
     */
    static std::vector<int> compute_linear_plan(const BeliefState& current_belief, const ProblemDef& problem, int sample_size,
                                                int* out_blocking_action_id = nullptr,
                                                std::vector<int>* out_blocking_fact_tokens = nullptr,
                                                bool* inout_has_guide_witness = nullptr,
                                                PartiallySpecifiedState* inout_guide_witness = nullptr,
                                                bool* out_belief_impossible = nullptr);

    /**
     * SDR's answer when a precondition (`blocked_rpn`) is possible but not
     * known: plan with world 0 chosen where it holds and the alternatives
     * where it fails, so the plan must first gain the knowledge that rules
     * them out. Empty if no such plan is found.
     */
    static std::vector<int> plan_identifying(const BeliefState& belief, const ProblemDef& problem,
                                             const std::vector<int>& blocked_rpn);

    /** Next action id to execute, -1 when the goal is reached, -2 on failure. */
    int get_next_action();

    /** Observation for the sensing action just returned by get_next_action(). False if unexpected or contradictory. */
    bool apply_observation(bool observation_value);

    /** Replaces the plan being followed (used by tests). */
    void set_plan_queue(const std::vector<int>& forced_plan) {
        plan_queue = forced_plan;
        next_action_index = 0;
    }

    BeliefState& get_mutable_belief() {
        return belief;
    }

private:
    BeliefState belief;
    const ProblemDef& global_problem;

    std::vector<int> plan_queue;
    size_t next_action_index;

    /** Set while a dispatched sensing action waits for its observation. */
    bool expecting_observation;
    int pending_sensing_action_id;

    /** How many times execution has left each belief (loop guard). */
    std::unordered_map<PartiallySpecifiedState, size_t, StateHasher> visited_physical_states;

    /** World 0, advanced with every dispatched action; dropped when an observation contradicts it. */
    bool has_guide_witness_{false};
    PartiallySpecifiedState guide_witness_;

    /** How often plan_to_observe_deadend has tried sensing each fact. */
    std::unordered_map<int, int> sensing_attempt_tracker;

    int find_loop_breaking_sensing_action(const PartiallySpecifiedState& current_state);
    bool check_goal(const PartiallySpecifiedState& state) const;
    std::vector<int> get_plan_from_solver(const PartiallySpecifiedState& state);
    /** True on a certain dead end; on a possible one, queues a sensing action (false). */
    bool handle_contingent_deadends(const PartiallySpecifiedState& state);
    int plan_to_observe_deadend(const PartiallySpecifiedState& current_state, const std::vector<int>& target_fluents);
};

} // namespace CPOR
