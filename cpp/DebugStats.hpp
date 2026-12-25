#pragma once
#include <cstdlib>
#include <iostream>

/**
 * @file DebugStats.hpp
 * @brief Optional search statistics, enabled by the environment variable CPOR_DEBUG_STATS.
 *
 * Counts what the exhaustive search and the Z3 queries do and how long they
 * take; prints a one-line [STATS] summary at the end of a solve, and
 * periodically during long runs. When the variable is not set every
 * recording function is a single boolean check.
 */
namespace CPOR {
namespace DebugStats {

inline bool enabled() {
    static bool e = std::getenv("CPOR_DEBUG_STATS") != nullptr;
    return e;
}

// Exhaustive search (CPORSolver::solve_from_node).
inline long solve_from_node_calls = 0;
inline int max_depth_seen = 0;
inline long depth_cap_hits = 0;
inline long solved_cache_hits = 0;
inline long failed_cache_hits = 0;
inline long cycle_hits = 0;
inline long goal_reached_successes = 0;
inline long or_node_successes = 0;
inline long and_node_successes = 0;
inline long fallback_calls = 0;              ///< times the CPOR loop fell back to the exhaustive search

// Scoring candidate actions in the exhaustive search.
inline long candidate_block_calls = 0;
inline double candidate_block_total_ms = 0.0;
inline long rescue_calls = 0;                ///< candidates re-scored on a history-consistent sample
inline long branch_admissibility_checks = 0; ///< Z3 checks of sensing outcomes
inline long ff_calls = 0;
inline double ff_total_ms = 0.0;

// "Walk, then sense" search (find_resolving_sensing_action_via_prefix).
inline long prefix_search_found_direct = 0;   ///< a sensing action was applicable immediately
inline long prefix_search_found_chained = 0;  ///< found after some classical actions
inline long prefix_search_exhausted = 0;      ///< nothing reachable observes the fact
inline long prefix_search_cut_off_depth = 0;  ///< stopped at the depth limit
inline long prefix_search_cut_off_budget = 0; ///< stopped at the visited-beliefs limit

// Z3.
inline long z3_solver_calls = 0;              ///< single-step queries (Z3Manager)
inline double z3_solver_total_ms = 0.0;
inline long bmc_readd_calls = 0;              ///< history solver synchronised to a node
inline double bmc_readd_total_ms = 0.0;
inline long bmc_readd_assertions_total = 0;
inline long bmc_check_calls = 0;              ///< history queries
inline double bmc_check_total_ms = 0.0;
inline long bmc_evictions = 0;

inline void print_summary();

inline void record_solve_from_node_call(int depth) {
    if (!enabled()) return;
    solve_from_node_calls++;
    if (depth > max_depth_seen) max_depth_seen = depth;
}
inline void record_depth_cap_hit() { if (enabled()) depth_cap_hits++; }
inline void record_solved_cache_hit() { if (enabled()) solved_cache_hits++; }
inline void record_failed_cache_hit() { if (enabled()) failed_cache_hits++; }
inline void record_cycle_hit() { if (enabled()) cycle_hits++; }
inline void record_goal_reached_success() { if (enabled()) goal_reached_successes++; }
inline void record_or_node_success() { if (enabled()) or_node_successes++; }
inline void record_and_node_success() { if (enabled()) and_node_successes++; }
inline void record_fallback_call() { if (enabled()) fallback_calls++; }

inline void record_candidate_block(double ms) {
    if (!enabled()) return;
    candidate_block_calls++;
    candidate_block_total_ms += ms;
    if (candidate_block_calls % 200 == 0) print_summary();
}
inline void record_rescue_call() { if (enabled()) rescue_calls++; }
inline void record_branch_admissibility_check() { if (enabled()) branch_admissibility_checks++; }
inline void record_ff_call(double ms) {
    if (!enabled()) return;
    ff_calls++;
    ff_total_ms += ms;
}

inline void record_prefix_search_found_direct() { if (enabled()) prefix_search_found_direct++; }
inline void record_prefix_search_found_chained() { if (enabled()) prefix_search_found_chained++; }
inline void record_prefix_search_exhausted() { if (enabled()) prefix_search_exhausted++; }
inline void record_prefix_search_cut_off_depth() { if (enabled()) prefix_search_cut_off_depth++; }
inline void record_prefix_search_cut_off_budget() { if (enabled()) prefix_search_cut_off_budget++; }

inline void record_z3_call(double ms) {
    if (!enabled()) return;
    z3_solver_calls++;
    z3_solver_total_ms += ms;
    if (z3_solver_calls % 500 == 0) print_summary();
}
inline void record_bmc_readd(double ms, long num_assertions) {
    if (!enabled()) return;
    bmc_readd_calls++;
    bmc_readd_total_ms += ms;
    bmc_readd_assertions_total += num_assertions;
}
inline void record_bmc_check(double ms) {
    if (!enabled()) return;
    bmc_check_calls++;
    bmc_check_total_ms += ms;
}
inline void record_bmc_eviction() { if (enabled()) bmc_evictions++; }

inline void print_summary() {
    if (!enabled()) return;
    std::cerr << "[STATS] solve_from_node_calls=" << solve_from_node_calls
              << " max_depth_seen=" << max_depth_seen
              << " depth_cap_hits=" << depth_cap_hits
              << " solved_cache_hits=" << solved_cache_hits
              << " failed_cache_hits=" << failed_cache_hits
              << " cycle_hits=" << cycle_hits
              << " goal_reached_successes=" << goal_reached_successes
              << " or_node_successes=" << or_node_successes
              << " and_node_successes=" << and_node_successes
              << " fallback_calls=" << fallback_calls
              << " | candidate_block_calls=" << candidate_block_calls
              << " candidate_block_total_ms=" << candidate_block_total_ms
              << " rescue_calls=" << rescue_calls
              << " branch_admissibility_checks=" << branch_admissibility_checks
              << " ff_calls=" << ff_calls
              << " ff_total_ms=" << ff_total_ms
              << " | prefix_search_found_direct=" << prefix_search_found_direct
              << " prefix_search_found_chained=" << prefix_search_found_chained
              << " prefix_search_exhausted=" << prefix_search_exhausted
              << " prefix_search_cut_off_depth=" << prefix_search_cut_off_depth
              << " prefix_search_cut_off_budget=" << prefix_search_cut_off_budget
              << " | z3_solver_calls=" << z3_solver_calls
              << " z3_solver_total_ms=" << z3_solver_total_ms
              << " bmc_readd_calls=" << bmc_readd_calls
              << " bmc_readd_total_ms=" << bmc_readd_total_ms
              << " bmc_readd_assertions_total=" << bmc_readd_assertions_total
              << " bmc_check_calls=" << bmc_check_calls
              << " bmc_check_total_ms=" << bmc_check_total_ms
              << " bmc_evictions=" << bmc_evictions
              << std::endl;
}

} // namespace DebugStats
} // namespace CPOR
