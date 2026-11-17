#include "SDRPlanner.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include "ActionApplier.hpp"
#include "Constraints.hpp"
#include "DeadEndManager.hpp"
#include "DebugStats.hpp"
#include "Evaluator.hpp"
#include "FFBridge.hpp"
#include "FFSolver.hpp"
#include "KnowledgeTranslation.hpp"
#include "Regression.hpp"

namespace CPOR {

namespace {

/** Alternative worlds next to the assumed-real one (the C# engine's Options.TagsCount). */
constexpr int SDR_MAX_ALTERNATIVE_TAGS = 2;

/** Worlds sampled per planning call. */
constexpr int SDR_SAMPLE_COUNT = 5;

bool same_facts(const PartiallySpecifiedState& a, const PartiallySpecifiedState& b, const ProblemDef& problem) {
    for (int f = 0; f < problem.total_predicates; ++f) {
        if (a.is_true(f) != b.is_true(f)) return false;
    }
    return true;
}

/** Whether a fully known world agrees with every known fact of a belief. */
bool agrees_with_belief(const PartiallySpecifiedState& world, const PartiallySpecifiedState& belief, const ProblemDef& problem) {
    for (int f = 0; f < problem.total_predicates; ++f) {
        if (belief.is_unknown(f)) continue;
        if (belief.is_true(f) != world.is_true(f)) return false;
    }
    return true;
}

/**
 * SDR's planning step: FF on the knowledge translation of `primary` (the
 * world assumed real) plus up to SDR_MAX_ALTERNATIVE_TAGS distinct worlds
 * from `pool`. If FF finds no plan, fewer alternatives are tried, and
 * finally classical planning on `primary` alone.
 */
std::vector<int> plan_for_worlds(const PartiallySpecifiedState& primary, const std::vector<PartiallySpecifiedState>& pool,
                                 const ProblemDef& problem) {
    std::vector<PartiallySpecifiedState> others;
    for (const auto& w : pool) {
        if (static_cast<int>(others.size()) >= SDR_MAX_ALTERNATIVE_TAGS) break;
        if (same_facts(w, primary, problem)) continue;
        bool duplicate = false;
        for (const auto& o : others) if (same_facts(o, w, problem)) { duplicate = true; break; }
        if (!duplicate) others.push_back(w);
    }
    for (int extra = static_cast<int>(others.size()); extra >= 1; --extra) {
        std::vector<PartiallySpecifiedState> worlds{primary};
        worlds.insert(worlds.end(), others.begin(), others.begin() + extra);
        PartiallySpecifiedState initial;
        auto translated = KnowledgeTranslation::build(problem, worlds, initial);
        if (!translated) break;
        std::vector<int> plan = FFBridge::search_problem(*translated, initial);
        if (!plan.empty()) return plan;
    }
    return FFSolver::search(primary, problem);
}

} // namespace

SDRPlanner::SDRPlanner(const PartiallySpecifiedState& initial_state, const ProblemDef& problem)
    : belief(initial_state),
      global_problem(problem),
      next_action_index(0),
      expecting_observation(false),
      pending_sensing_action_id(-1) {}

// ----------------------------------------------------------------------------
// Planning steps shared with the CPOR loop
// ----------------------------------------------------------------------------

std::vector<int> SDRPlanner::compute_linear_plan(
    const BeliefState& current_belief,
    const ProblemDef& problem,
    int sample_size,
    int* out_blocking_action_id,
    std::vector<int>* out_blocking_fact_tokens,
    bool* inout_has_guide_witness,
    PartiallySpecifiedState* inout_guide_witness,
    bool* out_belief_impossible)
{
    if (out_blocking_action_id) *out_blocking_action_id = -1;
    if (out_blocking_fact_tokens) out_blocking_fact_tokens->clear();
    if (out_belief_impossible) *out_belief_impossible = false;

    const PartiallySpecifiedState& real_belief = current_belief.get_current_state();

    // 1. Worlds consistent with the whole history.
    std::vector<PartiallySpecifiedState> sampled_states = current_belief.sample_current_worlds(problem, sample_size);
    if (sampled_states.empty()) {
        if (inout_has_guide_witness) *inout_has_guide_witness = false;
        if (out_belief_impossible) *out_belief_impossible = true;
        return {};
    }

    // 2. World 0: the inherited one while it still agrees with the belief, otherwise a sampled one.
    bool inherited_witness = inout_has_guide_witness && *inout_has_guide_witness && inout_guide_witness &&
                             agrees_with_belief(*inout_guide_witness, real_belief, problem);
    PartiallySpecifiedState primary_guide_state = inherited_witness ? *inout_guide_witness : sampled_states[0];
    if (inherited_witness) sampled_states.push_back(primary_guide_state);

    // 3. Plan on the knowledge translation; if world 0 is a dead end, try the others as world 0.
    auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    std::vector<int> candidate_plan = plan_for_worlds(primary_guide_state, sampled_states, problem);
    if (DebugStats::enabled()) {
        DebugStats::record_ff_call(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    if (candidate_plan.empty()) {
        if (inout_has_guide_witness) *inout_has_guide_witness = false;
        for (const auto& alt : sampled_states) {
            if (same_facts(alt, primary_guide_state, problem)) continue;
            candidate_plan = plan_for_worlds(alt, sampled_states, problem);
            if (!candidate_plan.empty()) {
                primary_guide_state = alt;
                break;
            }
        }
    }

    if (candidate_plan.empty()) {
        // No plan at all: report the facts most likely to blame -- the
        // unknown goal facts, or else every unknown fact.
        if (out_blocking_fact_tokens) {
            for (int token : problem.goal_rpn) {
                if (token >= 0 && real_belief.is_unknown(token)) out_blocking_fact_tokens->push_back(token);
            }
            if (out_blocking_fact_tokens->empty()) {
                for (int pred_id = 0; pred_id < problem.total_predicates; ++pred_id) {
                    if (real_belief.is_unknown(pred_id)) out_blocking_fact_tokens->push_back(pred_id);
                }
            }
        }
        return {};
    }

    // World 0 as it is before the plan: the caller advances it with the actions it executes.
    const PartiallySpecifiedState primary_at_start = primary_guide_state;

    // 4. Keep the longest prefix that is safe in every sampled world.
    std::vector<int> robust_plan;
    robust_plan.reserve(candidate_plan.size());
    for (int action_id : candidate_plan) {
        const GroundedAction& action = problem.actions[action_id];

        // 4A. The precondition must hold in every world.
        bool is_unsafe = false;
        for (const PartiallySpecifiedState& witness : sampled_states) {
            if (Evaluator::evaluate_rpn_raw(action.precondition_rpn, witness) != VAL_TRUE) { is_unsafe = true; break; }
        }
        if (is_unsafe) {
            if (out_blocking_action_id) *out_blocking_action_id = action_id;
            break;
        }

        // 4B. Apply it in every world.
        for (PartiallySpecifiedState& witness : sampled_states) ActionApplier::apply_action(action, witness);
        ActionApplier::apply_action(action, primary_guide_state);

        // 4C. It must not lead into a known dead end in any world.
        for (const PartiallySpecifiedState& witness : sampled_states) {
            if (DeadEndManager::check_dead_ends(witness) == DeadEndStatus::FATAL) { is_unsafe = true; break; }
        }
        if (is_unsafe) {
            if (out_blocking_action_id) *out_blocking_action_id = action_id;
            break;
        }

        // 4D. Keep it.
        robust_plan.push_back(action_id);

        // 4E. After a sensing action the plan follows world 0's outcome; only
        // the worlds that agree with it remain relevant (the caller branches here).
        if (action.observe_predicate_id != -1) {
            uint8_t primary_observation = Evaluator::evaluate_rpn_raw({action.observe_predicate_id}, primary_guide_state);
            std::vector<PartiallySpecifiedState> agreeing;
            for (auto& witness : sampled_states) {
                if (Evaluator::evaluate_rpn_raw({action.observe_predicate_id}, witness) == primary_observation) {
                    agreeing.push_back(std::move(witness));
                }
            }
            sampled_states = std::move(agreeing);
            if (sampled_states.empty()) sampled_states.push_back(primary_guide_state);
        }
    }

    if (inout_has_guide_witness && inout_guide_witness) {
        *inout_guide_witness = primary_at_start;
        *inout_has_guide_witness = true;
    }
    return robust_plan;
}

std::vector<int> SDRPlanner::plan_identifying(const BeliefState& belief, const ProblemDef& problem,
                                              const std::vector<int>& blocked_rpn) {
    std::vector<PartiallySpecifiedState> holds = belief.sample_current_worlds(problem, 1, &blocked_rpn);
    if (holds.empty()) return {};  // the precondition can't hold at all
    std::vector<int> negated = RegressionEngine::negate_rpn(blocked_rpn);
    std::vector<PartiallySpecifiedState> fails = belief.sample_current_worlds(problem, SDR_MAX_ALTERNATIVE_TAGS, &negated);
    if (fails.empty()) return {};  // the precondition already holds in every world
    for (int extra = static_cast<int>(fails.size()); extra >= 1; --extra) {
        std::vector<PartiallySpecifiedState> worlds{holds[0]};
        worlds.insert(worlds.end(), fails.begin(), fails.begin() + extra);
        PartiallySpecifiedState initial;
        auto translated = KnowledgeTranslation::build(problem, worlds, initial);
        if (!translated) break;
        std::vector<int> plan = FFBridge::search_problem(*translated, initial);
        if (!plan.empty()) return plan;
    }
    return {};
}

// ----------------------------------------------------------------------------
// Online session
// ----------------------------------------------------------------------------

bool SDRPlanner::check_goal(const PartiallySpecifiedState& state) const {
    if (Evaluator::evaluate(global_problem.goal_rpn, state, EvalMode::PESSIMISTIC)) return true;
    return belief.is_entailed_by_history(global_problem.goal_rpn, global_problem);
}

int SDRPlanner::find_loop_breaking_sensing_action(const PartiallySpecifiedState& current_state) {
    for (const auto& action : global_problem.actions) {
        if (action.observe_predicate_id != -1 && current_state.is_unknown(action.observe_predicate_id) &&
            Evaluator::evaluate(action.precondition_rpn, current_state, EvalMode::PESSIMISTIC)) {
            return action.id;
        }
    }
    return -1;
}

std::vector<int> SDRPlanner::get_plan_from_solver(const PartiallySpecifiedState& state) {
    // World 0 (the guide witness) is kept across calls while it agrees with
    // the belief, so the hidden-state hypothesis stays consistent with the
    // actions already taken under it.
    std::vector<PartiallySpecifiedState> pool = belief.sample_current_worlds(global_problem, SDR_SAMPLE_COUNT);
    if (has_guide_witness_ && !agrees_with_belief(guide_witness_, state, global_problem)) {
        has_guide_witness_ = false;
    }
    if (!has_guide_witness_) {
        if (pool.empty()) return {};
        guide_witness_ = pool[0];
        has_guide_witness_ = true;
    } else {
        pool.push_back(guide_witness_);
    }

    std::vector<int> plan = plan_for_worlds(guide_witness_, pool, global_problem);
    if (!plan.empty()) return plan;

    // World 0 is a dead end: try the other worlds as world 0.
    for (const auto& alt : pool) {
        if (same_facts(alt, guide_witness_, global_problem)) continue;
        std::vector<int> alt_plan = plan_for_worlds(alt, pool, global_problem);
        if (!alt_plan.empty()) {
            guide_witness_ = alt;
            has_guide_witness_ = true;
            return alt_plan;
        }
    }
    has_guide_witness_ = false;
    return {};
}

int SDRPlanner::get_next_action() {
    if (expecting_observation) {
        std::cerr << "CRITICAL: Cannot dispatch action. System is locked waiting for an observation." << std::endl;
        return -2;
    }

    const PartiallySpecifiedState& current_state = belief.get_current_state();

    // 1. Goal.
    if (check_goal(current_state)) {
        std::cout << "[SDR] Goal reached successfully." << std::endl;
        return -1;
    }

    // 2. Dead ends (may queue a sensing action).
    if (handle_contingent_deadends(current_state)) {
        return -2;
    }

    // 3. The next planned action whose precondition is known to hold. A step
    // that holds only in the sampled worlds is preceded by a sensing action
    // observing what blocks it, or by an identification plan; otherwise replan.
    int action_to_execute = -1;
    constexpr int MAX_REPLAN_ATTEMPTS = 5;
    for (int attempt = 0; attempt < MAX_REPLAN_ATTEMPTS; ++attempt) {
        if (next_action_index >= plan_queue.size()) {
            plan_queue = get_plan_from_solver(current_state);
            if (plan_queue.empty()) {
                std::cerr << "CRITICAL: Classical solver failed to find a path from the current belief state." << std::endl;
                return -2;
            }
            next_action_index = 0;
        }

        int candidate = plan_queue[next_action_index];
        const std::vector<int>& candidate_pre = global_problem.actions[candidate].precondition_rpn;
        if (Evaluator::evaluate(candidate_pre, current_state, EvalMode::PESSIMISTIC)) {
            action_to_execute = candidate;
            break;
        }

        int resolver = -1;
        for (int token : candidate_pre) {
            if (token < 0 || !current_state.is_unknown(token)) continue;
            for (const auto& a : global_problem.actions) {
                if (a.observe_predicate_id == token &&
                    Evaluator::evaluate(a.precondition_rpn, current_state, EvalMode::PESSIMISTIC)) {
                    resolver = a.id;
                    break;
                }
            }
            if (resolver != -1) break;
        }
        if (resolver != -1) {
            plan_queue.insert(plan_queue.begin() + static_cast<long>(next_action_index), resolver);
            action_to_execute = resolver;
            break;
        }

        std::vector<int> identify = plan_identifying(belief, global_problem, candidate_pre);
        if (!identify.empty() &&
            Evaluator::evaluate(global_problem.actions[identify[0]].precondition_rpn, current_state, EvalMode::PESSIMISTIC)) {
            plan_queue = std::move(identify);
            next_action_index = 0;
            has_guide_witness_ = false;  // the identification plan assumes its own world
            action_to_execute = plan_queue[0];
            break;
        }

        plan_queue.clear();
        next_action_index = 0;
    }

    if (action_to_execute == -1) {
        // Last resort: any applicable sensing action on an unknown fact.
        int sensing_action = find_loop_breaking_sensing_action(current_state);
        if (sensing_action != -1) {
            plan_queue = { sensing_action };
            next_action_index = 0;
            action_to_execute = sensing_action;
        }
    }
    if (action_to_execute == -1) {
        std::cerr << "CRITICAL: Repeated replanning (" << MAX_REPLAN_ATTEMPTS
                  << " attempts) could not find an action whose precondition is "
                  << "known-true against the real belief." << std::endl;
        return -2;
    }

    // 4. Loop guard. Returning to a belief is normal (e.g. walking back after a
    // closed door); leaving the same belief again and again is not. From the
    // LOOP_SENSE_AFTER-th departure a sensing action is forced; at
    // LOOP_ABORT_AFTER the session gives up.
    PartiallySpecifiedState predicted_next_state = current_state;
    ActionApplier::apply_action(global_problem.actions[action_to_execute], predicted_next_state);
    constexpr size_t LOOP_SENSE_AFTER = 3;
    constexpr size_t LOOP_ABORT_AFTER = 10;
    auto visited_it = visited_physical_states.find(predicted_next_state);
    if (visited_it != visited_physical_states.end() && visited_it->second >= LOOP_SENSE_AFTER) {
        std::cout << "[SDR] WARNING: Physical cycle detected on action " << action_to_execute << "." << std::endl;
        int alternative_action = find_loop_breaking_sensing_action(current_state);
        if (alternative_action != -1) {
            std::cout << "[SDR] Forcing branching decision: Injecting sensing action " << alternative_action << std::endl;
            plan_queue = { alternative_action };
            next_action_index = 0;
            action_to_execute = alternative_action;
        } else if (visited_it->second >= LOOP_ABORT_AFTER) {
            std::cerr << "CRITICAL: Agent is trapped in a physical loop with no available sensing actions. Aborting." << std::endl;
            return -2;
        }
    }

    // 5. Dispatch.
    visited_physical_states[current_state] += 1;
    next_action_index++;
    if (has_guide_witness_) {
        ActionApplier::apply_action(global_problem.actions[action_to_execute], guide_witness_);
    }
    if (global_problem.actions[action_to_execute].observe_predicate_id != -1) {
        // The belief is updated when the observation arrives.
        expecting_observation = true;
        pending_sensing_action_id = action_to_execute;
    } else {
        belief.apply_forward_action(action_to_execute, predicted_next_state);
    }
    return action_to_execute;
}

bool SDRPlanner::apply_observation(bool observation_value) {
    if (!expecting_observation || pending_sensing_action_id == -1) {
        std::cerr << "CRITICAL ERROR: Received an observation, but the planner is not currently expecting one." << std::endl;
        return false;
    }
    const GroundedAction& sensing_action = global_problem.actions[pending_sensing_action_id];
    if (sensing_action.observe_predicate_id == -1) {
        std::cerr << "CRITICAL ERROR: The pending action (ID: " << pending_sensing_action_id
                  << ") is not a sensing action." << std::endl;
        return false;
    }

    // The sensing action's own effects happen first; the observation reads the result.
    PartiallySpecifiedState updated_state = belief.get_current_state();
    ActionApplier::apply_action(sensing_action, updated_state);
    updated_state.set_known_value(sensing_action.observe_predicate_id, observation_value);

    // SDR's replanning rule: the rest of the plan was made for world 0; if
    // the observation contradicts world 0 (or there is no world 0), replan.
    if (has_guide_witness_ &&
        guide_witness_.is_true(sensing_action.observe_predicate_id) != observation_value) {
        has_guide_witness_ = false;
    }
    if (!has_guide_witness_) {
        plan_queue.clear();
        next_action_index = 0;
    }

    // Deductions from the observation: provenance and constraints, until nothing changes.
    updated_state.apply_provenance_deductions();
    bool is_consistent = apply_constraint_deductions(updated_state, global_problem);
    updated_state.apply_provenance_deductions();
    is_consistent = apply_constraint_deductions(updated_state, global_problem) && is_consistent;
    if (!is_consistent) {
        std::cerr << "FATAL ERROR: The observation (" << observation_value
                  << " for predicate ID " << sensing_action.observe_predicate_id
                  << ") contradicts the problem's initial-state constraints." << std::endl;
        return false;
    }

    belief.apply_forward_action(pending_sensing_action_id, updated_state);
    expecting_observation = false;
    pending_sensing_action_id = -1;
    return true;
}

// ----------------------------------------------------------------------------
// Dead ends
// ----------------------------------------------------------------------------

bool SDRPlanner::handle_contingent_deadends(const PartiallySpecifiedState& state) {
    bool maybe_deadend = false;
    std::vector<int> unknown_deadend_fluents;

    for (const auto& rpn : global_problem.deadend_rpns) {
        if (Evaluator::evaluate(rpn, state, EvalMode::PESSIMISTIC)) {
            std::cerr << "CRITICAL: Agent is in a confirmed DeadEndTrue. Aborting." << std::endl;
            return true;
        }
        if (Evaluator::evaluate(rpn, state, EvalMode::OPTIMISTIC)) {
            // Possibly a dead end, unless the history rules it out.
            if (belief.is_entailed_by_history(RegressionEngine::negate_rpn(rpn), global_problem)) continue;
            maybe_deadend = true;
            for (int token : rpn) {
                if (token >= 0 && state.is_unknown(token) &&
                    std::find(unknown_deadend_fluents.begin(), unknown_deadend_fluents.end(), token) == unknown_deadend_fluents.end()) {
                    unknown_deadend_fluents.push_back(token);
                }
            }
        }
    }

    if (!maybe_deadend) return false;
    std::cout << "[SDR] MaybeDeadEnd detected. Suspending primary plan to resolve uncertainty." << std::endl;
    int sensing_action_id = plan_to_observe_deadend(state, unknown_deadend_fluents);
    if (sensing_action_id == -1) {
        std::cerr << "CRITICAL: Agent is in a MaybeDeadEnd but cannot find a valid sensing action to resolve it. Aborting." << std::endl;
        return true;
    }
    plan_queue = { sensing_action_id };
    next_action_index = 0;
    return false;
}

int SDRPlanner::plan_to_observe_deadend(const PartiallySpecifiedState& current_state, const std::vector<int>& target_fluents) {
    constexpr int MAX_SENSING_RETRIES = 3;
    for (int target_fluent : target_fluents) {
        if (sensing_attempt_tracker[target_fluent] >= MAX_SENSING_RETRIES) {
            std::cout << "[SDR] WARNING: Reached sensing limit for fluent " << target_fluent << ". Skipping." << std::endl;
            continue;
        }
        for (const auto& action : global_problem.actions) {
            if (action.observe_predicate_id == target_fluent &&
                Evaluator::evaluate(action.precondition_rpn, current_state, EvalMode::PESSIMISTIC)) {
                sensing_attempt_tracker[target_fluent]++;
                return action.id;
            }
        }
    }
    return -1;
}

} // namespace CPOR
