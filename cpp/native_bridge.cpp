#include "native_bridge.h"
#include <iostream>
#include <vector>
#include "ActionApplier.hpp"
#include "BeliefState.hpp"
#include "CPORSolver.hpp"
#include "Constraints.hpp"
#include "DeadEndManager.hpp"
#include "DebugStats.hpp"
#include "Evaluator.hpp"
#include "FFBridge.hpp"
#include "ProblemData.hpp"
#include "SDRPlanner.hpp"
#include "SDRSampler.hpp"
#include "State.hpp"

namespace {

CPOR::CPORSolver* global_solver = nullptr;
CPOR::SDRPlanner* global_sdr_session = nullptr;
PartiallySpecifiedState* global_sim_ground_truth = nullptr;

/**
 * The initial belief: listed true/false facts are known, everything else is
 * unknown (open world). Also analyses which actions can break which initial
 * constraint, and applies the constraint deductions (all constraints hold initially).
 */
PartiallySpecifiedState build_owa_initial_state() {
    ProblemDef& problem = get_global_problem();
    PartiallySpecifiedState initial_state(problem.total_predicates, problem.total_functions);
    for (int fact_id : problem.initial_true_facts) initial_state.set_known_value(fact_id, true);
    for (int fact_id : problem.initial_false_facts) initial_state.set_known_value(fact_id, false);
    for (const auto& group : problem.oneofs) {
        for (int fact_id : group) initial_state.set_unknown(fact_id);
    }
    CPOR::analyze_constraints(problem);
    CPOR::apply_constraint_deductions(initial_state, problem);
    return initial_state;
}

void build_ff() {
    bool ff_ready = CPOR::FFBridge::build(get_global_problem());
    std::cout << "[FF] Relaxed-planning-graph heuristic "
              << (ff_ready ? "available for this problem." : "not usable for this problem (falling back to bounded BFS heuristic).")
              << std::endl;
}

bool is_valid_node_idx(int node_idx) {
    return global_solver != nullptr && node_idx >= 0 &&
           static_cast<size_t>(node_idx) < global_solver->get_node_count();
}

} // namespace

extern "C" {

// ----------------------------------------------------------------------------
// Loading a problem
// ----------------------------------------------------------------------------

void init_problem(int total_predicates, int total_functions) {
    reset_global_problem();
    // Per-thread Z3 state and the dead-end cache belong to the previous problem.
    CPOR::SDRSampler::reset_z3_state();
    CPOR::DeadEndManager::reset_for_new_problem();

    ProblemDef& problem = get_global_problem();
    problem.total_predicates = total_predicates;
    problem.total_functions = total_functions;
    problem.comparable_mask.assign((total_predicates / 64) + 1, ~0ULL);
}

void add_initial_fact(int fact_id) {
    get_global_problem().initial_true_facts.push_back(fact_id);
}

void add_initial_false_fact(int fact_id) {
    get_global_problem().initial_false_facts.push_back(fact_id);
}

void add_initial_function_value(int func_id, double value) {
    get_global_problem().initial_function_values.push_back({func_id, value});
}

void set_goal_rpn(int* rpn_array, int length) {
    get_global_problem().goal_rpn.assign(rpn_array, rpn_array + length);
}

void add_oneof_group(int* fact_ids, int length) {
    get_global_problem().oneofs.emplace_back(fact_ids, fact_ids + length);
}

void add_or_clause(int* fact_ids, uint8_t* values, int length) {
    std::vector<std::pair<int, bool>> clause;
    for (int i = 0; i < length; ++i) clause.push_back({fact_ids[i], values[i] != 0});
    if (!clause.empty()) get_global_problem().or_clauses.push_back(std::move(clause));
}

void add_deadend_rpn(int* rpn_array, int length) {
    if (length > 0) get_global_problem().deadend_rpns.emplace_back(rpn_array, rpn_array + length);
}

void set_problem_is_simple(bool is_simple) {
    get_global_problem().is_simple = is_simple;
}

void add_grounded_action_to_cpp(int action_id, int* pre_rpn, int pre_len,
                                int* eff_facts, uint8_t* eff_vals, int eff_len, int observe_id) {
    GroundedAction action;
    action.id = action_id;
    action.observe_predicate_id = observe_id;
    action.precondition_rpn.assign(pre_rpn, pre_rpn + pre_len);
    for (int i = 0; i < eff_len; ++i) action.guaranteed_effects.push_back({eff_facts[i], eff_vals[i] != 0});
    get_global_problem().actions.push_back(std::move(action));
}

void add_conditional_effect_to_action(int action_id, int* cond_rpn, int cond_len,
                                      int* eff_facts, uint8_t* eff_vals, int eff_len) {
    for (auto& action : get_global_problem().actions) {
        if (action.id != action_id) continue;
        ConditionalEffect ce;
        ce.condition_rpn.assign(cond_rpn, cond_rpn + cond_len);
        for (int i = 0; i < eff_len; ++i) ce.effects.push_back({eff_facts[i], eff_vals[i] != 0});
        action.conditional_effects.push_back(std::move(ce));
        return;
    }
    std::cerr << "CRITICAL: add_conditional_effect_to_action called for unknown action_id "
              << action_id << "; conditional effect dropped." << std::endl;
}

void add_nondeterministic_effect(int action_id, int fluent_id) {
    get_global_problem().actions[action_id].non_deterministic_effects.push_back(fluent_id);
}

void print_problem_stats(void) {
    const ProblemDef& problem = get_global_problem();
    std::cout << "=== C++ Native Memory Verification ===" << std::endl;
    std::cout << "Total Predicates: " << problem.total_predicates << std::endl;
    std::cout << "Initial Facts: " << problem.initial_true_facts.size()
              << " true, " << problem.initial_false_facts.size() << " false" << std::endl;
    std::cout << "Actions Loaded: " << problem.actions.size() << std::endl;
    std::cout << "======================================" << std::endl;
}

// ----------------------------------------------------------------------------
// Offline planning
// ----------------------------------------------------------------------------

bool solve_native_cpor_loop(void) {
    std::cout << "\n=== Starting Native CPOR Stack-Based Outer Loop ===" << std::endl;
    delete global_solver;
    global_solver = new CPOR::CPORSolver();

    PartiallySpecifiedState initial_state = build_owa_initial_state();
    build_ff();
    int root_idx = global_solver->create_root_node(initial_state);
    bool success = global_solver->solve_cpor_loop(root_idx);

    if (success) {
        std::cout << ">>> SUCCESS: Contingent Plan Found (CPOR loop)! <<<" << std::endl;
        std::cout << "Total Universes Explored (Node Count): " << global_solver->get_node_count() << std::endl;
    }
    std::cout << "Exhaustive-search fallback invocations: " << global_solver->get_fallback_invocation_count() << std::endl;
    CPOR::DebugStats::print_summary();
    return success;
}

bool solve_native(void) {
    std::cout << "\n=== Starting Native CPOR AND/OR Search ===" << std::endl;
    delete global_solver;
    global_solver = new CPOR::CPORSolver();

    PartiallySpecifiedState initial_state = build_owa_initial_state();
    build_ff();
    int root_idx = global_solver->create_root_node(initial_state);

    std::vector<int> current_path_indices;
    current_path_indices.reserve(1024);
    bool success;
    try {
        success = global_solver->solve_from_node(root_idx, current_path_indices);
    } catch (const std::exception& e) {
        // No C++ exception may cross into Python.
        std::cerr << "[solve_native] exhaustive search failed: " << e.what() << std::endl;
        success = false;
    }

    if (success) {
        std::cout << ">>> SUCCESS: Contingent Plan Found! <<<" << std::endl;
        std::cout << "Total Universes Explored (Node Count): " << global_solver->get_node_count() << std::endl;
    }
    return success;
}

int get_cpor_loop_fallback_count(void) {
    return global_solver ? global_solver->get_fallback_invocation_count() : -1;
}

int get_root_node_index(void) {
    return 0;
}

int get_chosen_action(int node_idx) {
    return is_valid_node_idx(node_idx) ? global_solver->get_node(node_idx).chosen_action_id : -1;
}

int get_node_is_solved(int node_idx) {
    return (is_valid_node_idx(node_idx) && global_solver->get_node(node_idx).is_solved) ? 1 : 0;
}

int get_single_child(int node_idx) {
    return is_valid_node_idx(node_idx) ? global_solver->get_node(node_idx).single_child_idx : -1;
}

int get_true_child(int node_idx) {
    return is_valid_node_idx(node_idx) ? global_solver->get_node(node_idx).true_child_idx : -1;
}

int get_false_child(int node_idx) {
    return is_valid_node_idx(node_idx) ? global_solver->get_node(node_idx).false_child_idx : -1;
}

// ----------------------------------------------------------------------------
// Online SDR session
// ----------------------------------------------------------------------------

void sdr_session_init(void) {
    delete global_sdr_session;
    PartiallySpecifiedState initial_state = build_owa_initial_state();
    build_ff();
    global_sdr_session = new CPOR::SDRPlanner(initial_state, get_global_problem());
}

int sdr_get_next_action(void) {
    if (!global_sdr_session) return -2;
    try {
        return global_sdr_session->get_next_action();
    } catch (const std::exception&) {
        return -2;
    }
}

bool sdr_apply_observation(bool observation_value) {
    if (!global_sdr_session) return false;
    try {
        return global_sdr_session->apply_observation(observation_value);
    } catch (const std::exception&) {
        return false;
    }
}

void sdr_session_destroy(void) {
    delete global_sdr_session;
    global_sdr_session = nullptr;
}

// ----------------------------------------------------------------------------
// Simulator
// ----------------------------------------------------------------------------

bool sim_session_init(void) {
    delete global_sim_ground_truth;
    global_sim_ground_truth = nullptr;

    // A world consistent with the initial belief, its oneofs and its or-clauses.
    PartiallySpecifiedState initial_belief = build_owa_initial_state();
    auto samples = CPOR::BeliefState(initial_belief).sample_current_worlds(get_global_problem(), 1);
    if (samples.empty()) return false;
    global_sim_ground_truth = new PartiallySpecifiedState(samples[0]);
    return true;
}

bool sim_apply_action(int action_id) {
    if (!global_sim_ground_truth) return false;
    const ProblemDef& problem = get_global_problem();
    if (action_id < 0 || static_cast<size_t>(action_id) >= problem.actions.size()) return false;

    const GroundedAction& action = problem.actions[action_id];
    if (!Evaluator::evaluate(action.precondition_rpn, *global_sim_ground_truth, EvalMode::PESSIMISTIC)) return false;
    try {
        ActionApplier::apply_action(action, *global_sim_ground_truth);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

int sim_get_fact_value(int fact_id) {
    if (!global_sim_ground_truth || fact_id < 0 || fact_id >= get_global_problem().total_predicates) return -1;
    if (global_sim_ground_truth->is_true(fact_id)) return 1;
    if (global_sim_ground_truth->is_false(fact_id)) return 0;
    return -1;
}

bool sim_is_goal_reached(void) {
    if (!global_sim_ground_truth) return false;
    return Evaluator::evaluate(get_global_problem().goal_rpn, *global_sim_ground_truth, EvalMode::PESSIMISTIC);
}

void sim_session_destroy(void) {
    delete global_sim_ground_truth;
    global_sim_ground_truth = nullptr;
}

} // extern "C"
