#pragma once
#include <stdint.h>

/*
 * The C interface of libcpor_core.so, called from Python through ctypes
 * (up_cpor/native_api.py, which declares the same signatures).
 *
 * Usage: load a problem (init_problem first, then the add_* / set_* calls),
 * then either build a plan tree (solve_native_cpor_loop or solve_native) and
 * read it with the node getters, run an online SDR session (sdr_*), or run
 * the simulator (sim_*). One problem, one plan tree, one session and one
 * simulator exist at a time.
 */
#ifdef __cplusplus
extern "C" {
#endif

/* --- Loading a problem ------------------------------------------------------ */

/** Replaces the loaded problem with an empty one with this many facts and numeric functions. */
void init_problem(int total_predicates, int total_functions);
void add_initial_fact(int fact_id);
void add_initial_false_fact(int fact_id);
void add_initial_function_value(int func_id, double value);
void set_goal_rpn(int* rpn_array, int length);
/** "Exactly one of these facts is true" in the initial state. */
void add_oneof_group(int* fact_ids, int length);
/** "At least one literal holds" in the initial state; literal i is fact_ids[i] with value values[i] != 0. */
void add_or_clause(int* fact_ids, uint8_t* values, int length);
void add_deadend_rpn(int* rpn_array, int length);
/** Enables Plan Graph Compaction (only for problems without conditional effects). */
void set_problem_is_simple(bool is_simple);
/** Adds the next action; ids must be 0, 1, 2, ... in order. observe_id is -1 for a classical action. */
void add_grounded_action_to_cpp(int action_id, int* pre_rpn, int pre_len,
                                int* eff_facts, uint8_t* eff_vals, int eff_len, int observe_id);
void add_conditional_effect_to_action(int action_id, int* cond_rpn, int cond_len,
                                      int* eff_facts, uint8_t* eff_vals, int eff_len);
void add_nondeterministic_effect(int action_id, int fluent_id);
void print_problem_stats(void);

/* --- Offline planning ---------------------------------------------------------- */

/** Builds the plan tree with the CPOR loop; returns whether a plan was found. */
bool solve_native_cpor_loop(void);
/** Builds the plan tree with the exhaustive AND/OR search only. */
bool solve_native(void);
/** Exhaustive-search fallbacks used by the last solve_native_cpor_loop, or -1. */
int get_cpor_loop_fallback_count(void);

int get_root_node_index(void);
/** The action executed at a node; -1 for a leaf or an invalid index. */
int get_chosen_action(int node_idx);
int get_node_is_solved(int node_idx);
int get_single_child(int node_idx);
int get_true_child(int node_idx);
int get_false_child(int node_idx);

/* --- Online SDR session ---------------------------------------------------------- */

void sdr_session_init(void);
/** Next action id; -1 when the goal is reached, -2 on failure. */
int sdr_get_next_action(void);
/** Observation for the sensing action just returned; false if unexpected or contradictory. */
bool sdr_apply_observation(bool observation_value);
void sdr_session_destroy(void);

/* --- Simulator (one hidden world) ------------------------------------------------ */

/** Chooses a hidden world satisfying the initial constraints; false if none exists. */
bool sim_session_init(void);
/** Applies an action to the hidden world; false (no change) if it isn't applicable. */
bool sim_apply_action(int action_id);
/** 1 / 0 for a true / false fact of the hidden world; -1 without a session or for a bad id. */
int sim_get_fact_value(int fact_id);
bool sim_is_goal_reached(void);
void sim_session_destroy(void);

#ifdef __cplusplus
}
#endif
