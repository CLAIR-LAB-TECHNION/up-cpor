#include "CPORSolver.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include "Constraints.hpp"
#include "DebugStats.hpp"
#include "FFBridge.hpp"
#include "Regression.hpp"

namespace CPOR {

namespace {

/**
 * Keeps the history solver synchronised with a node of the exhaustive search:
 * enter_node on construction, exit_node on destruction (also when an
 * exception unwinds), then frees the node's encoding, which ensure_node_bmc
 * rebuilds if the node is visited again. Memory thus stays proportional to
 * the current search path rather than to the whole tree.
 */
struct BmcNodeScope {
    Z3BMCManager& bmc;
    int node_idx;
    BmcNodeScope(Z3BMCManager& b, int idx, int parent_idx) : bmc(b), node_idx(idx) { bmc.enter_node(node_idx, parent_idx); }
    ~BmcNodeScope() { bmc.exit_node(); bmc.evict(node_idx); }
    BmcNodeScope(const BmcNodeScope&) = delete;
    BmcNodeScope& operator=(const BmcNodeScope&) = delete;
};

/**
 * With the environment variable CPOR_DEBUG_FALLBACK set, prints why the CPOR
 * loop fell back to the exhaustive search (at most 6 times per process).
 */
void trace_fallback_trigger(const char* reason, int node_idx, const PlanNode* nodes,
                            const PartiallySpecifiedState& belief, const ProblemDef& problem,
                            int blocking_action_id, const std::vector<int>* blocking_fact_tokens) {
    static int remaining = std::getenv("CPOR_DEBUG_FALLBACK") ? 6 : 0;
    if (remaining <= 0) return;
    --remaining;
    int depth = 0;
    for (int c = node_idx; nodes[c].parent_idx != -1; c = nodes[c].parent_idx) ++depth;
    std::cerr << "[FALLBACK] reason=" << reason << " node=" << node_idx << " depth=" << depth << "\n";
    if (blocking_action_id != -1) {
        std::cerr << "  blocking action " << blocking_action_id << ", precondition facts: ";
        for (int t : problem.actions[blocking_action_id].precondition_rpn) {
            if (t >= 0) std::cerr << t << "(" << (belief.is_unknown(t) ? "?" : (belief.is_true(t) ? "T" : "F")) << ") ";
        }
        std::cerr << "\n";
    }
    if (blocking_fact_tokens != nullptr) {
        std::cerr << "  blocking facts:";
        for (int t : *blocking_fact_tokens) std::cerr << " " << t;
        std::cerr << "\n";
    }
    int known_true = 0, known_false = 0, unknown = 0;
    for (int f = 0; f < problem.total_predicates; ++f) {
        if (belief.is_unknown(f)) unknown++;
        else if (belief.is_true(f)) known_true++;
        else known_false++;
    }
    std::cerr << "  belief: true=" << known_true << " false=" << known_false << " unknown=" << unknown << "\n";
}

} // namespace

// ============================================================================
// Nodes, beliefs and history
// ============================================================================

int CPORSolver::create_root_node(const PartiallySpecifiedState& initial_state) {
    node_pool.emplace_back(initial_state, -1);
    return 0;
}

BeliefState CPORSolver::build_belief_state_for_node(int node_idx) const {
    std::vector<int> chain;
    for (int cursor = node_idx; cursor != -1; cursor = node_pool[cursor].parent_idx) chain.push_back(cursor);
    std::reverse(chain.begin(), chain.end());

    BeliefState belief(node_pool[chain.front()].state);
    for (size_t i = 1; i < chain.size(); ++i) {
        belief.apply_forward_action(node_pool[chain[i]].action_id, node_pool[chain[i]].state);
    }
    return belief;
}

void CPORSolver::ensure_node_bmc(int node_idx) {
    const ProblemDef& problem = get_global_problem();
    if (!tree_bmc.has_value()) tree_bmc.emplace(problem.total_predicates);
    if (tree_bmc->has(node_idx)) return;

    int parent_idx = node_pool[node_idx].parent_idx;
    if (parent_idx == -1) {
        tree_bmc->build_root(node_idx, node_pool[node_idx].state, problem);
        return;
    }
    ensure_node_bmc(parent_idx);
    tree_bmc->build_child(node_idx, parent_idx, problem.actions[node_pool[node_idx].action_id],
                          node_pool[node_idx].state, problem, &node_pool[parent_idx].state);
}

bool CPORSolver::apply_oneof_deductions(PartiallySpecifiedState& state) {
    return apply_constraint_deductions(state, get_global_problem());
}

void CPORSolver::expand_sensing_node(int node_idx, int action_id, int observe_fluent, const PartiallySpecifiedState& current_state) {
    // The sensing action's own effects (if any) happen first and the
    // observation reads the result, as in unified-planning. If the effects
    // already decide the observed fact, the other outcome is impossible.
    PartiallySpecifiedState after_effects = current_state;
    ActionApplier::apply_action(get_global_problem().actions[action_id], after_effects);

    auto make_branch = [&](bool value) {
        PartiallySpecifiedState branch = after_effects;
        if (!after_effects.is_unknown(observe_fluent)) {
            return std::make_pair(branch, after_effects.is_true(observe_fluent) == value);
        }
        branch.set_known_value(observe_fluent, value);
        // Deductions from the observation: provenance and constraints, both ways.
        branch.apply_provenance_deductions();
        bool possible = apply_oneof_deductions(branch);
        branch.apply_provenance_deductions();
        possible = apply_oneof_deductions(branch) && possible;
        return std::make_pair(branch, possible);
    };

    auto true_branch = make_branch(true);
    int t_idx = static_cast<int>(node_pool.size());
    node_pool.emplace_back(true_branch.first, action_id);
    node_pool[t_idx].parent_idx = node_idx;
    node_pool[t_idx].is_impossible = !true_branch.second;

    auto false_branch = make_branch(false);
    int f_idx = static_cast<int>(node_pool.size());
    node_pool.emplace_back(false_branch.first, action_id);
    node_pool[f_idx].parent_idx = node_idx;
    node_pool[f_idx].is_impossible = !false_branch.second;

    node_pool[node_idx].true_child_idx = t_idx;
    node_pool[node_idx].false_child_idx = f_idx;
}

bool CPORSolver::is_action_applicable(const GroundedAction& action, const PartiallySpecifiedState& state) {
    return Evaluator::evaluate(action.precondition_rpn, state, EvalMode::PESSIMISTIC);
}

// ============================================================================
// Exhaustive AND/OR search
// ============================================================================

int CPORSolver::find_cycle_ancestor_position(const PartiallySpecifiedState& state, const std::vector<int>& current_path_indices) const {
    for (size_t p = 0; p < current_path_indices.size(); ++p) {
        if (node_pool[current_path_indices[p]].state == state) return static_cast<int>(p);
    }
    return -2;
}

int CPORSolver::compute_heuristic(const PartiallySpecifiedState& state) {
    auto cached = heuristic_cache.find(state);
    if (cached != heuristic_cache.end()) return cached->second;
    int h = score_concrete_sample(state, get_global_problem());
    heuristic_cache[state] = h;
    return h;
}

int CPORSolver::score_concrete_sample(const PartiallySpecifiedState& sample, const ProblemDef& problem) {
    // FF when the problem is representable in it, otherwise a bounded
    // breadth-first search (a heuristic, so its budget is kept small).
    constexpr int HEURISTIC_MAX_EXPANSIONS = 20000;
    std::vector<int> path;
    auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (FFBridge::is_available()) {
        path = FFBridge::search(sample);
    } else {
        path = BFSSolver::solve(sample, problem, HEURISTIC_MAX_EXPANSIONS, /*verbose=*/false);
    }
    if (DebugStats::enabled()) {
        DebugStats::record_ff_call(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    if (!path.empty()) return static_cast<int>(path.size());
    return Evaluator::evaluate(problem.goal_rpn, sample, EvalMode::PESSIMISTIC) ? 0 : 999999;
}

int CPORSolver::score_sensing_candidate(const PartiallySpecifiedState& state, int observe_fluent) {
    // Each outcome is scored after the deductions the observation allows, so
    // a sensing action that narrows down hidden facts scores better.
    PartiallySpecifiedState branch_true = state;
    branch_true.set_known_value(observe_fluent, true);
    branch_true.apply_provenance_deductions();
    apply_oneof_deductions(branch_true);
    branch_true.apply_provenance_deductions();
    int h_true = compute_heuristic(branch_true);

    PartiallySpecifiedState branch_false = state;
    branch_false.set_known_value(observe_fluent, false);
    branch_false.apply_provenance_deductions();
    apply_oneof_deductions(branch_false);
    branch_false.apply_provenance_deductions();
    int h_false = compute_heuristic(branch_false);

    // An outcome without a found plan is not proven dead, so it gets a large
    // finite penalty instead of excluding the candidate.
    constexpr int UNRESOLVED_BRANCH_PENALTY = 200;
    if (h_true >= 999999) h_true = UNRESOLVED_BRANCH_PENALTY;
    if (h_false >= 999999) h_false = UNRESOLVED_BRANCH_PENALTY;

    // min, not sum: keeps sensing on the same scale as a classical action's
    // single-path score, so the two kinds of candidates compete fairly.
    return 1 + std::min(h_true, h_false);
}

bool CPORSolver::solve_from_node(int node_idx, std::vector<int>& current_path_indices, int depth, int* out_lowlink) {
    const ProblemDef& problem = get_global_problem();
    PartiallySpecifiedState current_state = node_pool[node_idx].state;

    ensure_node_bmc(node_idx);
    BmcNodeScope bmc_scope(*tree_bmc, node_idx, node_pool[node_idx].parent_idx);
    DebugStats::record_solve_from_node_call(depth);

    if (node_pool[node_idx].is_impossible) {
        node_pool[node_idx].is_solved = true;
        node_pool[node_idx].chosen_action_id = -1;
        node_pool[node_idx].single_child_idx = -1;
        node_pool[node_idx].true_child_idx = -1;
        node_pool[node_idx].false_child_idx = -1;
        if (out_lowlink) *out_lowlink = NO_CYCLE;
        return true;
    }
    if (depth > MAX_SEARCH_DEPTH) {
        DebugStats::record_depth_cap_hit();
        if (out_lowlink) *out_lowlink = -1;
        return false;
    }

    // An identical belief already solved: reuse its solution (and compaction data).
    auto solved_it = solved_cache.find(current_state);
    if (solved_it != solved_cache.end()) {
        const PlanNode& original = node_pool[solved_it->second];
        PlanNode& node = node_pool[node_idx];
        node.is_solved = true;
        node.chosen_action_id = original.chosen_action_id;
        node.single_child_idx = original.single_child_idx;
        node.true_child_idx = original.true_child_idx;
        node.false_child_idx = original.false_child_idx;
        node.relevant_known = original.relevant_known;
        node.relevant_hidden = original.relevant_hidden;
        node.relevant_constraints = original.relevant_constraints;
        node.has_relevance = original.has_relevance;
        node.history_dependent = original.history_dependent;
        DebugStats::record_solved_cache_hit();
        if (out_lowlink) *out_lowlink = NO_CYCLE;
        return true;
    }
    if (failed_cache.find(current_state) != failed_cache.end()) {
        DebugStats::record_failed_cache_hit();
        if (out_lowlink) *out_lowlink = NO_CYCLE;
        return false;
    }

    // A belief repeating on the current path is a cycle: fail here, and
    // report which ancestor it depends on.
    int ancestor_position = find_cycle_ancestor_position(current_state, current_path_indices);
    if (ancestor_position != -2) {
        DebugStats::record_cycle_hit();
        if (out_lowlink) *out_lowlink = ancestor_position;
        return false;
    }

    // A node can be searched again after an earlier attempt; clear its old child links.
    node_pool[node_idx].single_child_idx = -1;
    node_pool[node_idx].true_child_idx = -1;
    node_pool[node_idx].false_child_idx = -1;

    // Goal: known in the belief, or proved from the history (then history-dependent).
    if (Evaluator::evaluate(problem.goal_rpn, current_state, EvalMode::PESSIMISTIC)) {
        DebugStats::record_goal_reached_success();
        node_pool[node_idx].is_solved = true;
        node_pool[node_idx].history_dependent = false;
        solved_cache[current_state] = node_idx;
        if (out_lowlink) *out_lowlink = NO_CYCLE;
        return true;
    }
    if (tree_bmc->is_rpn_impossible(node_idx, RegressionEngine::negate_rpn(problem.goal_rpn))) {
        DebugStats::record_goal_reached_success();
        node_pool[node_idx].is_solved = true;
        node_pool[node_idx].history_dependent = true;
        if (out_lowlink) *out_lowlink = -1;
        return true;
    }

    current_path_indices.push_back(node_idx);

    // Candidates: every applicable action, scored by the heuristic. A
    // classical action whose score says "no plan" is re-scored on a world
    // consistent with the history (the belief alone can mislead FF); it is
    // dropped only if still no plan is found.
    std::vector<ActionCandidate> candidates;
    for (size_t i = 0; i < problem.actions.size(); ++i) {
        const GroundedAction& action = problem.actions[i];
        if (!is_action_applicable(action, current_state)) continue;
        auto start = DebugStats::enabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

        PartiallySpecifiedState projected_state = current_state;
        ActionApplier::apply_action(action, projected_state);

        bool skip = action.observe_predicate_id == -1 &&
                    find_cycle_ancestor_position(projected_state, current_path_indices) != -2;
        if (!skip) {
            int h;
            if (action.observe_predicate_id != -1) {
                h = score_sensing_candidate(projected_state, action.observe_predicate_id);
            } else {
                h = compute_heuristic(projected_state);
                if (h == 999999) {
                    DebugStats::record_rescue_call();
                    auto rescued_sample = tree_bmc->extend_and_sample(node_idx, action, projected_state, problem);
                    h = rescued_sample.has_value() ? score_concrete_sample(*rescued_sample, problem) : 999999;
                }
            }
            if (h < 999999) candidates.push_back({static_cast<int>(i), h});
        }
        if (DebugStats::enabled()) {
            DebugStats::record_candidate_block(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
    }
    std::sort(candidates.begin(), candidates.end());

    // The lowest path position any explored candidate depended on.
    int node_lowlink = NO_CYCLE;

    for (const auto& candidate : candidates) {
        const GroundedAction& action = problem.actions[candidate.action_idx];

        // Clear the links of a previously tried candidate.
        node_pool[node_idx].single_child_idx = -1;
        node_pool[node_idx].true_child_idx = -1;
        node_pool[node_idx].false_child_idx = -1;

        if (action.observe_predicate_id == -1) {
            // OR node: one child.
            PartiallySpecifiedState next_state = current_state;
            ActionApplier::apply_action(action, next_state);
            int pre_ancestor_position = find_cycle_ancestor_position(next_state, current_path_indices);
            if (pre_ancestor_position != -2) {
                DebugStats::record_cycle_hit();
                node_lowlink = std::min(node_lowlink, pre_ancestor_position);
                continue;
            }

            int child_idx = static_cast<int>(node_pool.size());
            node_pool.emplace_back(next_state, action.id);
            node_pool[child_idx].parent_idx = node_idx;
            node_pool[node_idx].single_child_idx = child_idx;

            int child_lowlink = NO_CYCLE;
            if (solve_from_node(child_idx, current_path_indices, depth + 1, &child_lowlink)) {
                DebugStats::record_or_node_success();
                node_pool[node_idx].is_solved = true;
                node_pool[node_idx].chosen_action_id = action.id;
                node_pool[node_idx].history_dependent = node_pool[child_idx].history_dependent;
                if (child_lowlink >= depth && !node_pool[node_idx].history_dependent) {
                    solved_cache[current_state] = node_idx;
                }
                current_path_indices.pop_back();
                if (out_lowlink) *out_lowlink = child_lowlink;
                return true;
            }
            node_lowlink = std::min(node_lowlink, child_lowlink);
            continue;
        }

        // AND node: a sensing action. A known observation gains nothing,
        // unless the action also has effects.
        if (!current_state.is_unknown(action.observe_predicate_id) && !action.has_effects()) continue;

        // An outcome impossible given the history needs no plan. The history
        // check reads this node's state, before the action, so it applies only
        // when the action cannot change the observed fact.
        DebugStats::record_branch_admissibility_check();
        const bool obs_unchanged = !action.may_write(action.observe_predicate_id);
        bool true_impossible = obs_unchanged && tree_bmc->is_impossible(node_idx, action.observe_predicate_id, true);
        bool false_impossible = obs_unchanged && tree_bmc->is_impossible(node_idx, action.observe_predicate_id, false);
        if (true_impossible && false_impossible) continue;

        expand_sensing_node(node_idx, action.id, action.observe_predicate_id, current_state);
        int t_idx = node_pool[node_idx].true_child_idx;
        int f_idx = node_pool[node_idx].false_child_idx;
        true_impossible = true_impossible || node_pool[t_idx].is_impossible;
        false_impossible = false_impossible || node_pool[f_idx].is_impossible;
        if (true_impossible && false_impossible) continue;

        // An impossible outcome is closed as solved; that conclusion depends on
        // the history, so it blocks caching (lowlink -1).
        int t_lowlink = NO_CYCLE;
        bool t_solved;
        if (true_impossible) {
            node_pool[t_idx].is_solved = true;
            node_pool[t_idx].history_dependent = true;
            t_solved = true;
            t_lowlink = -1;
        } else {
            t_solved = solve_from_node(t_idx, current_path_indices, depth + 1, &t_lowlink);
        }
        if (!t_solved) {
            node_lowlink = std::min(node_lowlink, t_lowlink);
            continue;
        }

        int f_lowlink = NO_CYCLE;
        bool f_solved;
        if (false_impossible) {
            node_pool[f_idx].is_solved = true;
            node_pool[f_idx].history_dependent = true;
            f_solved = true;
            f_lowlink = -1;
        } else {
            f_solved = solve_from_node(f_idx, current_path_indices, depth + 1, &f_lowlink);
        }

        if (f_solved) {
            DebugStats::record_and_node_success();
            node_pool[node_idx].is_solved = true;
            node_pool[node_idx].chosen_action_id = action.id;
            node_pool[node_idx].history_dependent =
                node_pool[t_idx].history_dependent || node_pool[f_idx].history_dependent;
            int candidate_lowlink = std::min(t_lowlink, f_lowlink);
            if (candidate_lowlink >= depth && !node_pool[node_idx].history_dependent) {
                solved_cache[current_state] = node_idx;
            }
            current_path_indices.pop_back();
            if (out_lowlink) *out_lowlink = candidate_lowlink;
            return true;
        }
        node_lowlink = std::min({node_lowlink, t_lowlink, f_lowlink});
    }

    current_path_indices.pop_back();

    // Every candidate failed. The failure is cached only if it depended on
    // nothing above this node.
    if (node_lowlink >= depth) {
        failed_cache.insert(current_state);
        if (out_lowlink) *out_lowlink = NO_CYCLE;
    } else if (out_lowlink) {
        *out_lowlink = node_lowlink;
    }
    return false;
}

// ============================================================================
// CPOR loop helpers
// ============================================================================

int CPORSolver::find_resolving_sensing_action(const std::vector<int>& blocked_precondition_rpn, const PartiallySpecifiedState& belief) {
    const ProblemDef& problem = get_global_problem();
    for (int token : blocked_precondition_rpn) {
        if (token < 0 || !belief.is_unknown(token)) continue;
        for (const auto& action : problem.actions) {
            if (action.observe_predicate_id == token &&
                Evaluator::evaluate(action.precondition_rpn, belief, EvalMode::PESSIMISTIC)) {
                return action.id;
            }
        }
    }
    return -1;
}

const std::vector<bool>& CPORSolver::get_predicate_can_become_unknown(const ProblemDef& problem) {
    if (!predicate_can_become_unknown_.has_value()) {
        // A fact can become unknown through a non-deterministic effect, or a
        // conditional effect whose condition is unknown.
        std::vector<bool> can_become_unknown(problem.total_predicates, false);
        for (const auto& action : problem.actions) {
            for (int p : action.non_deterministic_effects) {
                if (p >= 0 && p < problem.total_predicates) can_become_unknown[p] = true;
            }
            for (const auto& ce : action.conditional_effects) {
                for (const auto& eff : ce.effects) {
                    if (eff.first >= 0 && eff.first < problem.total_predicates) can_become_unknown[eff.first] = true;
                }
            }
        }
        predicate_can_become_unknown_ = std::move(can_become_unknown);
    }
    return *predicate_can_become_unknown_;
}

int CPORSolver::find_resolving_sensing_action_via_prefix(const std::vector<int>& blocked_precondition_rpn,
                                                         const PartiallySpecifiedState& belief,
                                                         std::vector<int>& out_prefix_actions) {
    int direct = find_resolving_sensing_action(blocked_precondition_rpn, belief);
    if (direct != -1) {
        DebugStats::record_prefix_search_found_direct();
        return direct;
    }

    // If every fact of the formula is known and can never become unknown,
    // no chain of actions can produce a sensing opportunity.
    const ProblemDef& problem = get_global_problem();
    bool any_token_still_reachable = false;
    for (int token : blocked_precondition_rpn) {
        if (token < 0) continue;
        if (belief.is_unknown(token) || get_predicate_can_become_unknown(problem)[token]) {
            any_token_still_reachable = true;
            break;
        }
    }
    if (!any_token_still_reachable) {
        DebugStats::record_prefix_search_exhausted();
        return -1;
    }

    // Breadth-first over chains of classical actions whose preconditions are
    // known (so the chain is safe whatever the hidden facts are), bounded by
    // depth and by the number of beliefs visited.
    struct SearchState {
        PartiallySpecifiedState belief;
        std::vector<int> prefix;
    };
    std::vector<SearchState> frontier;
    frontier.push_back({belief, {}});
    std::unordered_set<PartiallySpecifiedState, StateHasher> visited;
    visited.insert(belief);

    for (int depth = 0; depth < MAX_SENSING_PREFIX_DEPTH && !frontier.empty(); ++depth) {
        std::vector<SearchState> next_frontier;
        for (const auto& node : frontier) {
            for (const auto& action : problem.actions) {
                if (action.observe_predicate_id != -1) continue;
                if (!is_action_applicable(action, node.belief)) continue;

                PartiallySpecifiedState next_belief = node.belief;
                ActionApplier::apply_action(action, next_belief);
                if (visited.count(next_belief)) continue;
                if (visited.size() >= MAX_PREFIX_VISITED_STATES) {
                    DebugStats::record_prefix_search_cut_off_budget();
                    return -1;
                }
                visited.insert(next_belief);

                std::vector<int> next_prefix = node.prefix;
                next_prefix.push_back(action.id);

                int resolver = find_resolving_sensing_action(blocked_precondition_rpn, next_belief);
                if (resolver != -1) {
                    DebugStats::record_prefix_search_found_chained();
                    out_prefix_actions = std::move(next_prefix);
                    return resolver;
                }
                next_frontier.push_back({std::move(next_belief), std::move(next_prefix)});
            }
        }
        frontier = std::move(next_frontier);
    }
    if (frontier.empty()) {
        DebugStats::record_prefix_search_exhausted();
    } else {
        DebugStats::record_prefix_search_cut_off_depth();
    }
    return -1;
}

bool CPORSolver::fallback_to_exhaustive_search(int node_idx) {
    ++fallback_invocation_count;
    DebugStats::record_fallback_call();
    std::vector<int> path;
    path.reserve(64);
    bool result;
    try {
        result = solve_from_node(node_idx, path);
    } catch (const std::exception&) {
        // Out of memory, or a malformed formula: treat the subtree as failed
        // (not cached, since this proves nothing about the belief).
        result = false;
    }
    if (!result) node_pool[node_idx].is_failed = true;
    close_node_and_propagate(node_idx);
    return result;
}

void CPORSolver::close_node_and_propagate(int node_idx) {
    int parent_idx = node_pool[node_idx].parent_idx;
    if (parent_idx == -1) return;

    bool parent_is_and_node = node_pool[parent_idx].true_child_idx != -1 ||
                              node_pool[parent_idx].false_child_idx != -1;

    if (!parent_is_and_node) {
        // OR parent: solved with its child, or searched exhaustively if the child failed.
        if (node_pool[node_idx].is_solved) {
            node_pool[parent_idx].is_solved = true;
            node_pool[parent_idx].history_dependent = node_pool[parent_idx].history_dependent || node_pool[node_idx].history_dependent;
            if (!node_pool[parent_idx].history_dependent) {
                solved_cache[node_pool[parent_idx].state] = parent_idx;
            }
            if (get_global_problem().is_simple) compute_and_register_relevance(parent_idx);
            close_node_and_propagate(parent_idx);
        } else {
            fallback_to_exhaustive_search(parent_idx);
        }
        return;
    }

    // AND parent: waits for both children.
    int true_idx = node_pool[parent_idx].true_child_idx;
    int false_idx = node_pool[parent_idx].false_child_idx;
    bool true_done = true_idx != -1 && (node_pool[true_idx].is_solved || node_pool[true_idx].is_failed);
    bool false_done = false_idx != -1 && (node_pool[false_idx].is_solved || node_pool[false_idx].is_failed);
    if (!true_done || !false_done) return;

    if (node_pool[true_idx].is_solved && node_pool[false_idx].is_solved) {
        node_pool[parent_idx].is_solved = true;
        node_pool[parent_idx].history_dependent =
            node_pool[true_idx].history_dependent || node_pool[false_idx].history_dependent;
        if (!node_pool[parent_idx].history_dependent) {
            solved_cache[node_pool[parent_idx].state] = parent_idx;
        }
        if (get_global_problem().is_simple) compute_and_register_relevance(parent_idx);
        close_node_and_propagate(parent_idx);
    } else {
        // One outcome failed: this sensing action doesn't work here; search
        // the parent's subtree exhaustively (it may choose another action).
        fallback_to_exhaustive_search(parent_idx);
    }
}

bool CPORSolver::try_resolve_via_sensing_branch(int cursor_idx, int blocking_action_id, const PartiallySpecifiedState& belief,
                                                const ProblemDef& problem, std::vector<int>& open_stack,
                                                const std::vector<int>* blocking_fact_tokens) {
    std::vector<int> prefix_actions;
    int resolver = -1;
    if (blocking_action_id != -1) {
        resolver = find_resolving_sensing_action_via_prefix(problem.actions[blocking_action_id].precondition_rpn, belief, prefix_actions);
    }
    if (resolver == -1 && blocking_fact_tokens != nullptr && !blocking_fact_tokens->empty()) {
        resolver = find_resolving_sensing_action_via_prefix(*blocking_fact_tokens, belief, prefix_actions);
    }
    if (resolver == -1) return false;

    // The prefix becomes a chain of classical nodes, then the sensing node branches.
    int chain_cursor = cursor_idx;
    PartiallySpecifiedState chain_belief = belief;
    for (int action_id : prefix_actions) {
        ActionApplier::apply_action(problem.actions[action_id], chain_belief);
        int child_idx = static_cast<int>(node_pool.size());
        node_pool.emplace_back(chain_belief, action_id);
        node_pool[child_idx].parent_idx = chain_cursor;
        node_pool[chain_cursor].single_child_idx = child_idx;
        node_pool[chain_cursor].chosen_action_id = action_id;
        chain_cursor = child_idx;
    }

    expand_sensing_node(chain_cursor, resolver, problem.actions[resolver].observe_predicate_id, chain_belief);
    node_pool[chain_cursor].chosen_action_id = resolver;
    open_stack.push_back(node_pool[chain_cursor].false_child_idx);
    open_stack.push_back(node_pool[chain_cursor].true_child_idx);
    return true;
}

// ============================================================================
// Plan Graph Compaction
// ============================================================================

void CPORSolver::compute_and_register_relevance(int node_idx) {
    const ProblemDef& problem = get_global_problem();
    if (!problem.is_simple) return;

    PlanNode& node = node_pool[node_idx];
    if (node.has_relevance || !node.is_solved) return;
    // A solution proved from this node's own history is valid only for it.
    if (node.history_dependent) return;

    std::vector<std::pair<int, bool>> combined_known;
    std::vector<int> combined_hidden;
    std::vector<int> combined_constraints;

    if (node.chosen_action_id == -1) {
        // Goal leaf: K = the goal's literals.
        auto extracted = flat_conjunction(problem.goal_rpn);
        if (!extracted.first) return;
        combined_known = std::move(extracted.second);
    } else {
        const GroundedAction& action = problem.actions[node.chosen_action_id];
        if (!action.conditional_effects.empty()) return;

        auto pre_extracted = flat_conjunction(action.precondition_rpn);
        if (!pre_extracted.first) return;
        combined_known = pre_extracted.second;

        if (node.true_child_idx != -1 || node.false_child_idx != -1) {
            // Sensing (AND) node: K = precondition + both children's K, H = the
            // observed fact + both children's H. Reusing the subtree commits to
            // both children's plans, so both children's requirements are needed.
            int t_idx = node.true_child_idx;
            int f_idx = node.false_child_idx;
            if (t_idx == -1 || f_idx == -1) return;
            // The union assumes the sensing action changes nothing but the
            // observed fact; one with effects is not registered.
            if (action.has_effects()) return;

            int observe_fluent = action.observe_predicate_id;
            if (observe_fluent < 0) return;
            combined_hidden.push_back(observe_fluent);

            // A child knows more than this node: the observed fact and whatever
            // the constraints deduced from it. A child requirement on such a
            // fact is "lifted": the fact must be unknown here, every fact of
            // every constraint mentioning it must have the same status as here,
            // and those constraints must be unbroken. The same observation then
            // reproduces the same deductions wherever the subtree is reused
            // (the role of the paper's O(n,l)).
            const auto& fact_constraints = get_fact_constraints(problem);
            const int n_oneof = static_cast<int>(problem.oneofs.size());
            auto constraint_facts = [&problem, n_oneof](int k, std::vector<int>& out) {
                out.clear();
                if (k < n_oneof) out = problem.oneofs[k];
                else for (const auto& lit : problem.or_clauses[k - n_oneof]) out.push_back(lit.first);
            };
            std::vector<int> facts_of_k;
            for (int child_idx : {t_idx, f_idx}) {
                const PlanNode& child = node_pool[child_idx];
                // An impossible outcome stays impossible wherever the lifted requirements hold.
                if (!child.has_relevance && !child.is_impossible) return;

                std::vector<char> deduced(problem.total_predicates, 0);
                for (int f = 0; f < problem.total_predicates; ++f) {
                    if (node.state.is_unknown(f) && !child.state.is_unknown(f)) deduced[f] = 1;
                }
                for (const auto& lit : child.relevant_known) {
                    if (!deduced[lit.first]) combined_known.push_back(lit);
                }
                for (int fid : child.relevant_hidden) combined_hidden.push_back(fid);
                for (int k : child.relevant_constraints) combined_constraints.push_back(k);

                for (int f = 0; f < problem.total_predicates; ++f) {
                    if (!deduced[f]) continue;
                    combined_hidden.push_back(f);
                    for (int k : fact_constraints[f]) {
                        combined_constraints.push_back(k);
                        constraint_facts(k, facts_of_k);
                        for (int g : facts_of_k) {
                            if (node.state.is_unknown(g)) combined_hidden.push_back(g);
                            else combined_known.push_back({g, node.state.is_true(g)});
                        }
                    }
                }
            }
        } else {
            // Classical (OR) node: the child's requirements regressed through the action.
            int child_idx = node.single_child_idx;
            if (child_idx == -1) return;
            const PlanNode& child = node_pool[child_idx];
            if (!child.has_relevance) return;

            std::unordered_set<int> det_written;
            for (const auto& eff : action.guaranteed_effects) det_written.insert(eff.first);
            std::unordered_set<int> nondet_written(action.non_deterministic_effects.begin(), action.non_deterministic_effects.end());

            for (const auto& lit : child.relevant_known) {
                if (det_written.count(lit.first)) continue;   // the action sets it
                if (nondet_written.count(lit.first)) return;  // inconsistent requirement
                combined_known.push_back(lit);
            }
            for (int fid : child.relevant_hidden) {
                if (nondet_written.count(fid)) continue;      // the action makes it unknown
                if (det_written.count(fid)) return;           // inconsistent requirement
                combined_hidden.push_back(fid);
            }
            for (int k : child.relevant_constraints) {
                for (int b : action.breaks_constraints) if (b == k) return;
                combined_constraints.push_back(k);
            }
        }
    }

    // Deduplicate; a fact required with both values, or both known and unknown, can't be met.
    std::vector<std::pair<int, bool>> deduped_known;
    for (const auto& lit : combined_known) {
        bool already_present = false;
        for (const auto& existing : deduped_known) {
            if (existing.first == lit.first) {
                if (existing.second != lit.second) return;
                already_present = true;
                break;
            }
        }
        if (!already_present) deduped_known.push_back(lit);
    }
    std::vector<int> deduped_hidden;
    for (int fid : combined_hidden) {
        if (std::find(deduped_hidden.begin(), deduped_hidden.end(), fid) == deduped_hidden.end()) deduped_hidden.push_back(fid);
    }
    for (const auto& lit : deduped_known) {
        if (std::find(deduped_hidden.begin(), deduped_hidden.end(), lit.first) != deduped_hidden.end()) return;
    }

    // The requirements must hold at the node itself.
    for (const auto& lit : deduped_known) {
        bool holds = lit.second ? node.state.is_true(lit.first) : node.state.is_false(lit.first);
        if (!holds) return;
    }
    for (int fid : deduped_hidden) {
        if (!node.state.is_unknown(fid)) return;
    }
    std::sort(combined_constraints.begin(), combined_constraints.end());
    combined_constraints.erase(std::unique(combined_constraints.begin(), combined_constraints.end()), combined_constraints.end());
    for (int k : combined_constraints) {
        if (node.state.is_constraint_broken(k)) return;
    }

    node.relevant_known = std::move(deduped_known);
    node.relevant_hidden = std::move(deduped_hidden);
    node.relevant_constraints = std::move(combined_constraints);
    node.has_relevance = true;
    closed_registry.push_back(node_idx);
}

const std::vector<std::vector<int>>& CPORSolver::get_fact_constraints(const ProblemDef& problem) {
    if (static_cast<int>(fact_constraints_.size()) != problem.total_predicates) {
        fact_constraints_.assign(problem.total_predicates, {});
        const int n_oneof = static_cast<int>(problem.oneofs.size());
        for (int k = 0; k < n_oneof; ++k) {
            for (int f : problem.oneofs[k]) fact_constraints_[f].push_back(k);
        }
        for (size_t c = 0; c < problem.or_clauses.size(); ++c) {
            for (const auto& lit : problem.or_clauses[c]) fact_constraints_[lit.first].push_back(n_oneof + static_cast<int>(c));
        }
    }
    return fact_constraints_;
}

bool CPORSolver::try_reuse_solved(int node_idx, const PartiallySpecifiedState& belief) {
    int original_idx = -1;
    auto solved_it = solved_cache.find(belief);
    if (solved_it != solved_cache.end()) {
        original_idx = solved_it->second;
    } else if (get_global_problem().is_simple) {
        original_idx = find_closed_relevance_match(belief);
    }
    if (original_idx == -1 || original_idx == node_idx) return false;

    const PlanNode& original = node_pool[original_idx];
    PlanNode& node = node_pool[node_idx];
    node.is_solved = true;
    node.chosen_action_id = original.chosen_action_id;
    node.single_child_idx = original.single_child_idx;
    node.true_child_idx = original.true_child_idx;
    node.false_child_idx = original.false_child_idx;
    node.relevant_known = original.relevant_known;
    node.relevant_hidden = original.relevant_hidden;
    node.relevant_constraints = original.relevant_constraints;
    node.has_relevance = original.has_relevance;
    node.history_dependent = original.history_dependent;
    return true;
}

int CPORSolver::find_closed_relevance_match(const PartiallySpecifiedState& belief) const {
    for (int idx : closed_registry) {
        const PlanNode& candidate = node_pool[idx];
        bool ok = true;
        for (const auto& lit : candidate.relevant_known) {
            bool holds = lit.second ? belief.is_true(lit.first) : belief.is_false(lit.first);
            if (!holds) { ok = false; break; }
        }
        if (!ok) continue;
        for (int fid : candidate.relevant_hidden) {
            if (!belief.is_unknown(fid)) { ok = false; break; }
        }
        if (!ok) continue;
        for (int k : candidate.relevant_constraints) {
            if (belief.is_constraint_broken(k)) { ok = false; break; }
        }
        if (ok) return idx;
    }
    return -1;
}

// ============================================================================
// The CPOR loop
// ============================================================================

bool CPORSolver::solve_cpor_loop(int root_idx) {
    const ProblemDef& problem = get_global_problem();
    std::vector<int> open_stack{root_idx};

    // Replanning rounds per popped node before falling back to the exhaustive search.
    constexpr int MAX_REPLAN_HOPS = 5;

    while (!open_stack.empty()) {
        int node_idx = open_stack.back();
        open_stack.pop_back();

        if (node_pool[node_idx].is_solved || node_pool[node_idx].is_failed) continue;
        if (node_pool[node_idx].is_impossible) {
            node_pool[node_idx].is_solved = true;
            close_node_and_propagate(node_idx);
            continue;
        }

        try {
        // A copy: creating nodes below may reallocate node_pool.
        const PartiallySpecifiedState node_belief = node_pool[node_idx].state;

        // 1. A known failure, or reuse of an identical solved belief or a compaction match.
        if (solved_cache.find(node_belief) == solved_cache.end() &&
            failed_cache.find(node_belief) != failed_cache.end()) {
            node_pool[node_idx].is_failed = true;
            close_node_and_propagate(node_idx);
            continue;
        }
        if (try_reuse_solved(node_idx, node_belief)) {
            close_node_and_propagate(node_idx);
            continue;
        }

        // 2. Goal.
        if (Evaluator::evaluate(problem.goal_rpn, node_belief, EvalMode::PESSIMISTIC)) {
            node_pool[node_idx].is_solved = true;
            solved_cache[node_belief] = node_idx;
            if (problem.is_simple) compute_and_register_relevance(node_idx);
            close_node_and_propagate(node_idx);
            continue;
        }

        // 3. Plan with SDR and execute the plan on the real belief, creating
        // nodes. The cursor is the node the plan has reached; wrapped_belief
        // is its belief with history; cursor_witness is world 0, advanced
        // with every action executed.
        BeliefState wrapped_belief = build_belief_state_for_node(node_idx);
        bool cursor_has_witness = node_pool[node_idx].has_guide_witness;
        PartiallySpecifiedState cursor_witness = node_pool[node_idx].guide_witness;
        int cursor_idx = node_idx;
        int segment_start = node_idx;  // first node of the current straight-line segment
        PartiallySpecifiedState cursor_belief = node_belief;
        std::vector<int> pending_plan;  // an identification plan to execute next

        for (int hop = 0; ; ++hop) {
            int blocking_action_id = -1;
            std::vector<int> blocking_fact_tokens;
            bool belief_impossible = false;
            std::vector<int> partial_plan;
            if (!pending_plan.empty()) {
                partial_plan = std::move(pending_plan);
                pending_plan.clear();
                cursor_has_witness = false;  // the identification plan assumes its own world
            } else {
                partial_plan = SDRPlanner::compute_linear_plan(wrapped_belief, problem, CPOR_LOOP_WITNESS_SAMPLE_COUNT,
                                                               &blocking_action_id, &blocking_fact_tokens,
                                                               &cursor_has_witness, &cursor_witness, &belief_impossible);
            }

            if (belief_impossible) {
                // No world is consistent with this history: the observation
                // outcome that led here cannot occur.
                node_pool[cursor_idx].is_solved = true;
                node_pool[cursor_idx].history_dependent = true;
                node_pool[cursor_idx].chosen_action_id = -1;
                node_pool[cursor_idx].single_child_idx = -1;
                close_node_and_propagate(cursor_idx);
                break;
            }

            if (partial_plan.empty()) {
                if (!try_resolve_via_sensing_branch(cursor_idx, blocking_action_id, cursor_belief, problem, open_stack, &blocking_fact_tokens)) {
                    trace_fallback_trigger("no plan", cursor_idx, node_pool.data(), cursor_belief, problem,
                                           blocking_action_id, &blocking_fact_tokens);
                    fallback_to_exhaustive_search(segment_start);
                }
                break;
            }

            bool branched = false;
            bool aborted = false;
            bool reused = false;

            for (int action_id : partial_plan) {
                const GroundedAction& action = problem.actions[action_id];

                // Reuse at every step: the cursor may already be solved elsewhere.
                if (cursor_idx != node_idx && try_reuse_solved(cursor_idx, cursor_belief)) {
                    close_node_and_propagate(cursor_idx);
                    reused = true;
                    break;
                }

                // The precondition must hold for the real belief: known in the
                // belief, or entailed by the history. Otherwise sense what
                // blocks it, or plan to identify the world first.
                bool pre_known = Evaluator::evaluate(action.precondition_rpn, cursor_belief, EvalMode::PESSIMISTIC);
                if (!pre_known && wrapped_belief.is_entailed_by_history(action.precondition_rpn, problem)) {
                    // Proved from this history only, so the node must not be reused by belief.
                    node_pool[cursor_idx].history_dependent = true;
                } else if (!pre_known) {
                    if (try_resolve_via_sensing_branch(cursor_idx, action_id, cursor_belief, problem, open_stack)) {
                        branched = true;
                    } else {
                        aborted = true;
                        pending_plan = SDRPlanner::plan_identifying(wrapped_belief, problem, action.precondition_rpn);
                        trace_fallback_trigger("precondition not known", cursor_idx, node_pool.data(), cursor_belief, problem,
                                               action_id, nullptr);
                    }
                    break;
                }

                if (action.observe_predicate_id != -1 &&
                    (cursor_belief.is_unknown(action.observe_predicate_id) || action.has_effects())) {
                    // Sensing: create both outcomes; continue the plan on the
                    // one world 0 predicts and push the other. A sensing action
                    // with effects is kept even if its outcome is known (then
                    // one outcome is impossible).
                    expand_sensing_node(cursor_idx, action.id, action.observe_predicate_id, cursor_belief);
                    int t_idx = node_pool[cursor_idx].true_child_idx;
                    int f_idx = node_pool[cursor_idx].false_child_idx;
                    node_pool[cursor_idx].chosen_action_id = action.id;

                    if (cursor_has_witness) ActionApplier::apply_action(action, cursor_witness);
                    bool witness_value = cursor_has_witness ? cursor_witness.is_true(action.observe_predicate_id) : true;
                    int preferred = witness_value ? t_idx : f_idx;
                    int other = witness_value ? f_idx : t_idx;
                    open_stack.push_back(other);

                    if (!cursor_has_witness || node_pool[preferred].is_impossible) {
                        // Nothing to continue with: plan the preferred outcome separately too.
                        if (cursor_has_witness) {
                            node_pool[preferred].has_guide_witness = true;
                            node_pool[preferred].guide_witness = cursor_witness;
                        }
                        open_stack.push_back(preferred);
                        branched = true;
                        break;
                    }
                    cursor_idx = preferred;
                    cursor_belief = node_pool[preferred].state;
                    wrapped_belief.apply_forward_action(action.id, cursor_belief);
                    segment_start = preferred;
                    continue;
                }

                // A sensing action with a known outcome and no effects changes nothing.
                if (action.observe_predicate_id != -1) continue;

                // Classical action: a new node.
                if (cursor_has_witness) ActionApplier::apply_action(action, cursor_witness);
                ActionApplier::apply_action(action, cursor_belief);
                wrapped_belief.apply_forward_action(action.id, cursor_belief);
                int child_idx = static_cast<int>(node_pool.size());
                node_pool.emplace_back(cursor_belief, action.id);
                node_pool[child_idx].parent_idx = cursor_idx;
                if (cursor_has_witness) {
                    node_pool[child_idx].has_guide_witness = true;
                    node_pool[child_idx].guide_witness = cursor_witness;
                }
                node_pool[cursor_idx].single_child_idx = child_idx;
                node_pool[cursor_idx].chosen_action_id = action.id;
                cursor_idx = child_idx;
            }

            if (reused) break;
            if (!aborted && !branched && cursor_idx != node_idx && try_reuse_solved(cursor_idx, cursor_belief)) {
                close_node_and_propagate(cursor_idx);
                break;
            }
            if (aborted) {
                if (!pending_plan.empty() && hop < MAX_REPLAN_HOPS) continue;
                fallback_to_exhaustive_search(segment_start);
                break;
            }
            if (branched) break;

            // The plan ran to its end: the goal should hold, in the belief or by the history.
            if (Evaluator::evaluate(problem.goal_rpn, cursor_belief, EvalMode::PESSIMISTIC)) {
                node_pool[cursor_idx].is_solved = true;
                solved_cache[cursor_belief] = cursor_idx;
                if (problem.is_simple) compute_and_register_relevance(cursor_idx);
                close_node_and_propagate(cursor_idx);
                break;
            }
            if (wrapped_belief.is_entailed_by_history(problem.goal_rpn, problem)) {
                node_pool[cursor_idx].is_solved = true;
                node_pool[cursor_idx].history_dependent = true;
                close_node_and_propagate(cursor_idx);
                break;
            }

            // Otherwise sense an unknown goal fact (or any unknown fact), or replan from here.
            std::vector<int> goal_blocking_tokens;
            for (int token : problem.goal_rpn) {
                if (token >= 0 && cursor_belief.is_unknown(token)) goal_blocking_tokens.push_back(token);
            }
            if (goal_blocking_tokens.empty()) {
                for (int pred_id = 0; pred_id < problem.total_predicates; ++pred_id) {
                    if (cursor_belief.is_unknown(pred_id)) goal_blocking_tokens.push_back(pred_id);
                }
            }
            const std::vector<int>* tokens_to_try = !goal_blocking_tokens.empty() ? &goal_blocking_tokens : &blocking_fact_tokens;
            if (try_resolve_via_sensing_branch(cursor_idx, blocking_action_id, cursor_belief, problem, open_stack, tokens_to_try)) {
                break;
            }
            if (hop < MAX_REPLAN_HOPS) continue;
            trace_fallback_trigger("goal not reached", cursor_idx, node_pool.data(), cursor_belief, problem,
                                   blocking_action_id, tokens_to_try);
            fallback_to_exhaustive_search(segment_start);
            break;
        }
        } catch (const std::exception&) {
            // Out of memory or a malformed formula: this node fails (not cached).
            node_pool[node_idx].is_failed = true;
            close_node_and_propagate(node_idx);
        }
    }

    return node_pool[root_idx].is_solved;
}

} // namespace CPOR
