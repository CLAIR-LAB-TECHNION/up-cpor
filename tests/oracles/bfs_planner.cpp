#pragma once
#include <algorithm>
#include <iostream>
#include <queue>
#include <unordered_map>
#include <vector>
#include "ActionApplier.hpp"
#include "Evaluator.hpp"
#include "ProblemData.hpp"
#include "State.hpp"

/**
 * @file BFSSolver.hpp
 * @brief Breadth-first classical search, used when FF is unavailable or finds no plan.
 */
namespace CPOR {

struct BFSNode {
    PartiallySpecifiedState state;
    int parent_index;  ///< index of the parent node, -1 for the root
    int action_id;     ///< action that produced this node, -1 for the root
};

class BFSSolver {
public:
    /**
     * Shortest plan from `current_state` to the goal (preconditions and goal
     * must be known true). Returns an empty plan if the start already
     * satisfies the goal, if no plan exists, or after `max_expansions`
     * expanded states.
     */
    static std::vector<int> solve(const PartiallySpecifiedState& current_state, const ProblemDef& problem,
                                  int max_expansions = 100000, bool verbose = true) {
        if (Evaluator::evaluate(problem.goal_rpn, current_state, EvalMode::PESSIMISTIC)) {
            if (verbose) std::cout << "[BFSSolver] Start state is already the goal." << std::endl;
            return {};
        }

        std::vector<BFSNode> node_arena;
        node_arena.reserve(static_cast<size_t>(max_expansions) + 1);
        std::unordered_map<PartiallySpecifiedState, int, StateHasher> visited;
        std::queue<int> open_list;

        node_arena.push_back({current_state, -1, -1});
        visited[current_state] = 0;
        open_list.push(0);

        int expanded = 0;
        while (!open_list.empty()) {
            int current_index = open_list.front();
            open_list.pop();
            // A copy: push_back below may reallocate the arena.
            const PartiallySpecifiedState curr_state = node_arena[current_index].state;

            for (const auto& action : problem.actions) {
                if (!Evaluator::evaluate(action.precondition_rpn, curr_state, EvalMode::PESSIMISTIC)) continue;

                PartiallySpecifiedState next_state = curr_state;
                ActionApplier::apply_action(action, next_state);
                if (visited.find(next_state) != visited.end()) continue;

                // The goal is tested when a state is generated.
                if (Evaluator::evaluate(problem.goal_rpn, next_state, EvalMode::PESSIMISTIC)) {
                    if (verbose) std::cout << "[BFSSolver] Goal found! Expanded " << expanded << " states." << std::endl;
                    return reconstruct_path(current_index, action.id, node_arena);
                }

                int next_index = static_cast<int>(node_arena.size());
                node_arena.push_back({next_state, current_index, action.id});
                visited[next_state] = next_index;
                open_list.push(next_index);
            }

            if (++expanded >= max_expansions) {
                if (verbose) std::cerr << "[BFSSolver] Expansion limit reached (" << max_expansions << ")." << std::endl;
                break;
            }
        }

        if (verbose) std::cout << "[BFSSolver] Search exhausted. No plan found." << std::endl;
        return {};
    }

private:
    /** The actions from the root to the goal: walk the parent links back, then reverse. */
    static std::vector<int> reconstruct_path(int final_parent_index, int final_action_id, const std::vector<BFSNode>& arena) {
        std::vector<int> path{final_action_id};
        int current = final_parent_index;
        while (current != -1 && arena[current].parent_index != -1) {
            path.push_back(arena[current].action_id);
            current = arena[current].parent_index;
        }
        std::reverse(path.begin(), path.end());
        return path;
    }
};

} // namespace CPOR
