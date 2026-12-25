#pragma once
#include <stdint.h>

/*
 * C interface to FF used by the C++ engine (cpp/FFBridge.cpp).
 *
 * The problem is loaded directly into FF's connectivity graph
 * (gop_conn / gef_conn / gft_conn); FF's own PDDL parsing and instantiation
 * are not used.
 */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Resets FF's per-search state (state hash tables, plan length, relaxed
 * planning graph flags). Called before every search.
 */
void ff_reset_search_state();

/*
 * Searches from the state given as a bitset over FF's facts (bit i set = fact
 * i true): enforced hill-climbing first, best-first search if that fails.
 * On success returns a malloc'ed array of operator indices (the caller frees
 * it) and sets *out_plan_length; returns NULL with length 0 if the state
 * already satisfies the goal, or NULL with length -1 if no plan was found.
 */
int* ff_search(const uint64_t* determinized_state_bitset, int* out_plan_length);

/*
 * Loads a grounded STRIPS problem, replacing any previously loaded one.
 *
 * Facts are 0..num_facts-1; negative literals must already be compiled into
 * separate "not-P" facts. Each effect belongs to operator effect_op[i]; its
 * precondition list (PC) must already contain the operator's precondition
 * plus the effect's own condition. Every operator needs at least one effect
 * (possibly with empty add/delete lists) so that its precondition is known.
 *
 * Flattened arrays: item i's slice is flat[offsets[i] .. offsets[i] + counts[i]).
 *
 * Returns 1 on success, 0 if an allocation failed.
 */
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

#ifdef __cplusplus
}
#endif
