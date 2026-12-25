#pragma once
#include <algorithm>
#include <iostream>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ActionApplier.hpp"
#include "BFSSolver.hpp"
#include "BeliefState.hpp"
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "SDRPlanner.hpp"
#include "State.hpp"
#include "Z3BMCManager.hpp"

namespace CPOR {

/**
 * A node of the plan tree. A node with a classical action has one child
 * (an OR node: the action is chosen); a node with a sensing action has a TRUE
 * and a FALSE child (an AND node: both must be solved).
 */
struct PlanNode {
    int action_id{-1};              ///< the action leading here from the parent (-1 at the root)
    PartiallySpecifiedState state;  ///< the belief at this node

    int single_child_idx{-1};       ///< child of a classical action
    int true_child_idx{-1};         ///< children of a sensing action
    int false_child_idx{-1};
    int parent_idx{-1};

    bool is_solved{false};
    bool is_failed{false};
    int chosen_action_id{-1};       ///< the action executed here; -1 for a leaf

    /**
     * The solution relies on a proof about this node's own history (a goal
     * or an impossible outcome proved with Z3). It is then not a function of
     * the belief alone, so it is never cached or reused at another node.
     */
    bool history_dependent{false};

    /**
     * This belief contradicts a still-valid initial-state constraint or the
     * sensing action's own effects: the observation outcome that produced it
     * cannot occur. Closed as solved with no action.
     */
    bool is_impossible{false};

    /**
     * Plan Graph Compaction data (problems without conditional effects only):
     * the subtree can be reused at any belief where the relevant_known
     * literals hold, the relevant_hidden facts are unknown, and the
     * relevant_constraints are unbroken. See compute_and_register_relevance.
     */
    std::vector<std::pair<int, bool>> relevant_known{};
    std::vector<int> relevant_hidden{};
    std::vector<int> relevant_constraints{};
    bool has_relevance{false};

    /** World 0 inherited from the parent (already advanced to this node), if any. */
    bool has_guide_witness{false};
    PartiallySpecifiedState guide_witness;

    PlanNode(const PartiallySpecifiedState& s, int act_id) : action_id(act_id), state(s) {}
};

/**
 * @class CPORSolver
 * @brief Builds a contingent plan tree.
 *
 * Two algorithms share the node pool:
 *  - solve_cpor_loop: CPOR (Maliah, Komarnitski & Shani, TAAS 2022). A stack
 *    of open nodes; each popped node gets a plan from SDR's planning step
 *    (SDRPlanner::compute_linear_plan), which is executed on the real belief,
 *    branching at sensing actions. Solved subtrees are reused (Plan Graph
 *    Compaction). Where it cannot progress, it falls back to:
 *  - solve_from_node: an exhaustive depth-first AND/OR search ordered by an
 *    FF-based heuristic, using Z3 over the node's history to recognise goals
 *    and impossible observation outcomes.
 *
 * Nodes are referred to by index into node_pool.
 */
class CPORSolver {
public:
    CPORSolver() {
        node_pool.reserve(500000);
    }

    const PlanNode& get_node(int idx) const { return node_pool[idx]; }
    size_t get_node_count() const { return node_pool.size(); }

    /** How many times the last solve_cpor_loop used the exhaustive fallback. */
    int get_fallback_invocation_count() const { return fallback_invocation_count; }

    int create_root_node(const PartiallySpecifiedState& initial_state);

    /** Builds the plan tree with the CPOR loop. Returns whether the root is solved. */
    bool solve_cpor_loop(int root_idx);

    /**
     * Exhaustive search from `node_idx`. `current_path_indices` holds the
     * nodes on the current search path (for cycle detection).
     *
     * `out_lowlink` reports what the result depends on, in path positions:
     *  - NO_CYCLE: nothing above this node, so the result may be cached;
     *  - P >= 0: the ancestor at path position P, still being solved; cached
     *    only once the search is back at that position;
     *  - -1: the depth limit or a proof about this node's history; never cached.
     */
    bool solve_from_node(int node_idx, std::vector<int>& current_path_indices, int depth = 0, int* out_lowlink = nullptr);

    static constexpr int NO_CYCLE = std::numeric_limits<int>::max();
    /** Depth limit of the exhaustive search (a limit hit is inconclusive, not a failure). */
    static constexpr int MAX_SEARCH_DEPTH = 400;

private:
    std::vector<PlanNode> node_pool;
    std::unordered_map<PartiallySpecifiedState, int, StateHasher> solved_cache;  ///< belief -> solved node
    std::unordered_set<PartiallySpecifiedState, StateHasher> failed_cache;       ///< beliefs proven unsolvable
    std::unordered_map<PartiallySpecifiedState, int, StateHasher> heuristic_cache;

    /** Nodes with compaction data, scanned by find_closed_relevance_match. */
    std::vector<int> closed_registry;

    /** The history encoding of the search tree (built lazily, one entry per node). */
    std::optional<Z3BMCManager> tree_bmc;

    int fallback_invocation_count{0};

    /** Worlds sampled per SDR planning call in the CPOR loop. */
    static constexpr int CPOR_LOOP_WITNESS_SAMPLE_COUNT = 5;

    /** Limits of the "walk, then sense" search (find_resolving_sensing_action_via_prefix). */
    static constexpr int MAX_SENSING_PREFIX_DEPTH = 30;
    static constexpr size_t MAX_PREFIX_VISITED_STATES = 2000;

    /** Fact id -> ids of the initial-state constraints mentioning it (built lazily). */
    std::vector<std::vector<int>> fact_constraints_;
    /** Per fact: whether some effect can make it unknown (built lazily). */
    std::optional<std::vector<bool>> predicate_can_become_unknown_;

    struct ActionCandidate {
        int action_idx;
        int h_score;
        bool operator<(const ActionCandidate& other) const { return h_score < other.h_score; }
    };

    // --- Beliefs and history --------------------------------------------------

    /** The node's belief with its history: the chain of nodes from the root, replayed. */
    BeliefState build_belief_state_for_node(int node_idx) const;
    /** Makes sure the node and all its ancestors are encoded in tree_bmc. */
    void ensure_node_bmc(int node_idx);
    /** Constraint deductions (Constraints.hpp); false if the belief is impossible. */
    bool apply_oneof_deductions(PartiallySpecifiedState& state);
    /** Creates the TRUE and FALSE children of a sensing node. */
    void expand_sensing_node(int node_idx, int action_id, int observe_fluent, const PartiallySpecifiedState& current_state);
    bool is_action_applicable(const GroundedAction& action, const PartiallySpecifiedState& state);

    // --- Exhaustive search ------------------------------------------------------

    /** Path position of a node with exactly this belief, or -2. */
    int find_cycle_ancestor_position(const PartiallySpecifiedState& state, const std::vector<int>& current_path_indices) const;
    /** Memoized score_concrete_sample of the belief itself (unknown facts read as false). */
    int compute_heuristic(const PartiallySpecifiedState& state);
    /** Length of FF's (or a bounded BFS's) plan from `sample`; 0 at the goal, 999999 if none was found. */
    int score_concrete_sample(const PartiallySpecifiedState& sample, const ProblemDef& problem);
    /** Score of a sensing action: 1 + the better of its two outcomes. */
    int score_sensing_candidate(const PartiallySpecifiedState& state, int observe_fluent);

    // --- CPOR loop -------------------------------------------------------------------

    /** Runs the exhaustive search on the node's subtree, then reports to its parent. */
    bool fallback_to_exhaustive_search(int node_idx);
    /** Passes a node's result up the tree (an AND node waits for both children). */
    void close_node_and_propagate(int node_idx);
    /** An applicable sensing action observing an unknown fact of `blocked_precondition_rpn`, or -1. */
    int find_resolving_sensing_action(const std::vector<int>& blocked_precondition_rpn, const PartiallySpecifiedState& belief);
    /**
     * Like find_resolving_sensing_action, but may first apply a short chain of
     * classical actions whose preconditions are known (e.g. walk somewhere,
     * then look). Fills `out_prefix_actions` with that chain.
     */
    int find_resolving_sensing_action_via_prefix(const std::vector<int>& blocked_precondition_rpn,
                                                 const PartiallySpecifiedState& belief,
                                                 std::vector<int>& out_prefix_actions);
    const std::vector<bool>& get_predicate_can_become_unknown(const ProblemDef& problem);
    /**
     * Branches at `cursor_idx` on a sensing action (reached through a prefix
     * if needed) that resolves the blocking action's precondition, or one of
     * `blocking_fact_tokens`; pushes both children. False if none is found.
     */
    bool try_resolve_via_sensing_branch(int cursor_idx, int blocking_action_id, const PartiallySpecifiedState& belief,
                                        const ProblemDef& problem, std::vector<int>& open_stack,
                                        const std::vector<int>* blocking_fact_tokens = nullptr);

    // --- Plan Graph Compaction (CPOR, Algorithms 3-4) -------------------------------

    /** Computes and registers a solved node's compaction data. */
    void compute_and_register_relevance(int node_idx);
    /** A registered node whose compaction data hold at `belief`, or -1. */
    int find_closed_relevance_match(const PartiallySpecifiedState& belief) const;
    /** Makes the node an alias of an already-solved one (exact belief or compaction match). */
    bool try_reuse_solved(int node_idx, const PartiallySpecifiedState& belief);
    const std::vector<std::vector<int>>& get_fact_constraints(const ProblemDef& problem);
};

} // namespace CPOR
